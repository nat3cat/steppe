# Steppe manual

How to use Steppe once it is [installed](installing.md). What doesn't work yet is in
[known limits](../known-limits.md).

If you know REAPER you will find your way around the arrangement, the mixer, effect chains and routing.
On macOS, use Cmd where this manual says Ctrl, and Option for Alt.

**Get going:** [Starting](#starting) · [Audio device](#audio-device) · [Projects](#projects)

**Make a song:** [Tracks](#tracks) · [Recording](#recording) · [Editing items](#editing-items) ·
[Timing audio](#timing-audio) · [MIDI editor](#midi-editor) · [Key and chords](#key-and-chords) ·
[Clip launcher](#clip-launcher) · [Music code](#music-code) · [Racks](#racks)

**Mix it:** [Plug-ins](#plug-ins) · [Mixing](#mixing) · [Routing](#routing) · [Automation](#automation) ·
[Modulation](#modulation) · [Rendering](#rendering)

**Connect things:** [MIDI controllers](#midi-controllers) · [Other machines](#other-machines) ·
[Agents (MCP)](#agents-mcp)

## Starting

Open Steppe from the application menu, or from a terminal:

```sh
steppe                 # a new project
steppe song.json       # open one
steppe --help          # every option
```

A new project is an empty timeline. Drop audio or MIDI files on it, and each gets a track. **Import** and
**Open project** in the middle do the same from a dialog, and **Add track** adds an empty one.

The four buttons above the track list open the **Mixer**, the **Racks**, the **Chords** row and the
**Clips** launcher. The **Browser** (`B`) has your plug-ins, chains and files, the **Inspector** (`I`) the
settings of what is selected. In a narrow window, menus and buttons that don't fit are under **…**. On a
short screen the mixer and the MIDI editor share the space below the timeline; **Editor**, **Mixer** and
**Arrange** switch between them.

Rest the pointer on a button, and the status line at the bottom says what it is and which key does the same.

### The transport bar

From left to right: the transport keys, then position, time, metre and tempo, then the playrate.

| Key | |
|---|---|
| `Space` | Play, stop |
| `Shift+Space` | Stop, and end every sound |
| `R` | Record, and end the recording while the song plays on |
| `L` | Loop on, off |
| `Home` or `W`, `End` | To the start, to the end |
| `M`, `Shift+R` | Add a marker, a region |
| `[`, `]` | To the previous, next marker |
| `=`, `-` | Zoom in, out |

- **You can start anywhere.** A note that began before the playhead sounds from its attack, and the bend, pedal and
  other controllers are where the song has them.
- Drag along the bar numbers of the ruler to choose a range, for the loop and for a render. Drag in the row
  below them to choose the punch range. Right-click there to copy one to the other or remove it.
- The click button is the metronome; right-click it to set how loud it is, for every project. It plays on the main
  master's [outputs](#hardware-audio) and is never recorded. The button beside it sets a count-in of 1, 2 or 4 bars
  before recording.
- Click the tempo to type it or tap it in. Audio is stretched with it and keeps its pitch. Clear **Stretch audio with
  it** to set the tempo a recording was played at. The song goes on at the beat it was at, and the loop and the punch
  range stay on their bars. Right-click it to [follow another machine](#other-machines).
- **Playrate** plays the whole song slower or faster, 0.25 to 4 times. Its menu chooses whether audio keeps
  its pitch. You can record at any playrate: play a fast part to the song at half speed, and at 1 it is as fast
  as the rest. Audio is then also an octave higher, as from tape, unless the pitch was kept while you recorded.
- The last button chooses how the view follows the playhead: a page at a time, not at all, or smoothly.
  While the view follows, the mouse wheel zooms around the playhead; otherwise around the pointer.

### The actions list

`?` or `Ctrl+Shift+P` lists everything Steppe can do. Search, press Enter to run it, or give it a key. An
action can also [follow a knob](#midi-controllers) on a controller.

**Edit > Mouse modifiers…** changes what dragging, clicking and the wheel do with Shift, Ctrl and Alt held.

### The side panel

The sidebar button at the far right, or `Alt+S`, opens and closes it. Each project remembers its state.

- **Inspector** (`I`) shows what is selected. For an item: name, start, length, gain, fades, speed, pitch,
  mute, loop, lock and takes. For a track: name, colour, volume, pan and your notes about it. With several
  selected, a field that differs reads "mixed", and what you type goes to all of them.
- **Browser** (`B`) has four pages. Select tracks and press Enter, or drag what you want onto a track.
  - **Plug-ins**. Search by name, maker, kind or use. Type *gong* for Rime or *mastering*
    for Cornice, Kestrel and Meridian. **Rescan** finds newly installed plug-ins.
  - **Chains**, the effect chains you saved.
  - **Files** on disk. **Play** previews an audio file on the same outputs as the song, but beside it: no meter,
    recording or render contains it. The bar beside the button shows the place in the file. Click or drag in it
    to go elsewhere; with the arrow keys it goes five seconds on or back.
  - **Media** already in the project. Using a file again makes no copy.
- **History** (`Ctrl+H`) has every step you can return to, the branches, and each command with who ran it.

### Appearance

**View > Appearance…** offers four designs. Everything stays in its place when you switch.

| | |
|---|---|
| [**Slate**](../images/gui.png) (default) | Graphite and mint, solid clips |
| [**Linen**](../images/gui-linen.png) | Cream paper, blue, serif headings |
| [**Ion**](../images/gui-ion.png) | Violet and lime, luminous notes |
| [**Ochre**](../images/gui-ochre.png) | Walnut, burnt orange, copper controls, tape labels |

`steppe --theme ochre` tries one without changing your choice. **Edit > Preferences… > Transport bar** puts
the bar at the top or the bottom. **View** also saves and recalls up to five arrangements of windows
(`Ctrl+Alt+1` to `5` saves, `Alt+1` to `5` recalls).

## Audio device

Steppe plays through JACK on Linux, which PipeWire provides, through Core Audio on macOS, and through WASAPI
or ASIO on Windows. **Edit > Audio device…** chooses the devices, the sample rate and the buffer size. A
change restarts audio at once and is kept for next time.

- **Linux:** the rate and buffer are requests. PipeWire changes the rate only when nothing else plays.
  **Force** holds both while Steppe runs, for every other program too.
- **macOS:** the rate is the device's own and stays after you quit. Allow the microphone when asked, or
  recording hears nothing.
- **Windows:** WASAPI shares the device and converts rates. ASIO takes one device for input and output, and
  its driver may round the buffer.

**If the device is missing**, Steppe starts on the default one and says so. Your choice is kept: when the
device is back, press **Refresh** or **Restart audio**. If nothing starts, the dialog says why. On Linux it is
usually that no JACK server runs; on Windows that another program holds the device.

**When it crackles**, look at the right end of the top bar. An amber note appears there and stays until
audio restarts:

| It says | Which means | Try |
|---|---|---|
| **dropouts** | the device did not get its audio in time | a larger buffer |
| **render gaps** | the song was not computed fast enough | a larger buffer, [freezing](#freezing) tracks |
| **processing errors** | a plug-in failed | **Restart** it in the FX window |
| **Audio stopped** | no device runs | **Edit > Audio device…** |

**Callback load** in the device dialog says how much of each buffer's time Steppe needed in 99 of 100
cases. Above 100% you will hear it.

**Edit > Preferences… > Advanced** has settings for how many threads work and where they run. The automatic
choices are good. On Linux you can also lock Steppe's memory and keep the processor out of deep sleep, which
helps at very small buffers and costs power.

## Projects

A project is a JSON file, with its audio in the `media` folder beside it. Move them together. If recordings lie
somewhere else, because **Copy imported audio** is off in the preferences, choose **File > Collect recordings…**
first: it says what it will copy into the folder, and which files are missing.

If audio files are not where the project expects them, a message names them when it opens, and the items that play
them are marked **missing**. **Find…** asks for a folder and looks through it and everything inside it. What it finds is
copied into the project's folder and plays again with all your edits. **File > Find missing audio…** does the same
later, and **Find…** on a missing row of the Browser's **Media** takes one file that you choose.

**Every step can be undone** (`Ctrl+Z`), whoever made it. The file keeps all branches with their steps, but
main's own undo history only when you save with **File > Save with undo history**.

**File > Import…** (`Ctrl+I`) brings in WAV, AIFF, FLAC, MP3, Ogg Vorbis and MIDI at the playhead: one file onto
the selected track, several onto new ones. A long file takes a moment to appear; the status line says how far it is,
and you can go on working.

**A MIDI file** with several parts, such as bass and drums, asks whether each gets a track of its own. In an empty
project it also offers its tempo and metre; anywhere else it plays at the project's tempo. Its tracks need instruments.

**File > Save template…** keeps the current project as a starting point, and **Load template…** begins a new one
from it.

### If Steppe stops unexpectedly

Steppe saves a copy every minute while you change something, for new projects too, and writes recordings to
disk as they are played. At the next start it lists what it found:

- **Recover** opens it. It is not saved until you save it.
- **Open autosave**, for a saved project, loads the later changes. The file stays as it was until you save.
- **Put back** adds recordings where they were played, as one step.
- **Delete** removes it for good. **Later** keeps everything; **File > Recover unsaved work…** shows the
  list again.

A power cut loses at most about five seconds of a recording. If the disk is full or fails while you record,
the status line says so at once: stop, save, and free some space. What was recorded until then is kept.

### Crash reports

After a crash a banner says what may have caused it. **Help > Crash reports…** shows the reports: what
happened, which plug-in was involved and how sure that is. They stay on your computer. They name plug-ins and
commands, never your project or its contents.

If a report points at a plug-in, Steppe asks before opening a project that uses it: load it **in a separate
process**, so that it can't close Steppe again; leave it **disabled** this time; or load it **normally**. The
project itself isn't changed. A disabled plug-in passes sound through and is marked amber; **Enable** loads it.

### Where things are

| | Settings | Unsaved projects, scripts, modules, presets |
|---|---|---|
| Linux | `~/.config/steppe` | `~/.local/share/steppe` |
| macOS | `~/Library/Application Support/steppe` | the same |
| Windows | `%APPDATA%\steppe` | the same |

Renders go to `~/Documents/steppe-media`, or the folder you choose in the render dialog.

If a settings file has something Steppe can't use, because you edited it or a newer version wrote it, the top of
**Edit > Preferences…** says what. The rest still applies, and the file as it was stays beside the new one with
`.bak` at the end.

To stop Steppe from a script, send it `SIGTERM`. It stops at once and does not ask about unsaved changes.

## Tracks

There are three kinds. A **channel** holds items and can have an input. A **buss** sums other tracks; a sign
of joining lines is before its name. A **master** plays to the outputs. `Ctrl+T` adds a channel,
`Ctrl+Alt+T` a buss.

| Button | |
|---|---|
| ring | Arm for [recording](#recording) |
| speaker | Hear the input: faint is off, solid is on, green is automatic |
| **M**, **S** | Mute, solo |
| **Ø** | Invert polarity |
| circles | Sum left and right to mono |
| **fx**, **+** | Open the effect chain; add a plug-in |
| **env** | [Automation](#automation) lanes |
| **out** | [Routing](#routing) |

Right-click a fader, a pan or a button for **MIDI learn**, **Modulate** and **Show lane**. Double-click a fader
or pan to reset it. Drag a row's lower edge to change its height; low rows hide their lower lines.

**Track > Save as template…** keeps the selected track with its plug-ins, and **Add from template…** makes another.

New tracks get the colour the fewest others have. Right-click a track and choose **Color…** to change it.

**Duplicate** in the same menu copies the selected tracks with all that belongs to them: plug-ins, items, clips, racks,
automation, sends and side chains, and with a buss the tracks in it. Tracks copied together play into each other's
copies as the originals do.

**Meters.** Read a level where the bar crosses a line: 0 is full scale. The number under the fader is the
fader's setting, the number under the meter the highest peak so far. It turns red over 0 dB. Click it to clear.

### Busses

Select a few tracks, right-click one and choose **Group into new buss…**. They now play through the buss, so
its fader and effects act on all of them. Other sends stay as they were.

- The arrow at a buss hides its tracks. They keep playing.
- Drag a buss to move it with its tracks. Dragging changes the order only.
- **Move to buss…** and **Move out of buss** in the menu change where a track plays. If it also has a send to
  that buss, remove one of the two.
- **Ungroup tracks** empties the buss and keeps it.

### Moving faders together

Select tracks and choose **Groups… > Create group from selected tracks…**. Members now share volume, mute and
solo; **Linked attributes…** in the group's menu adds pan and others. Differences in level are kept. Hold Alt when
you start a drag to move one member alone.

**edit** among those attributes links their items: a cut or a move applies to the matching item on every member,
which keeps the microphones of a drum kit together.

**Add VCA fader** gives the group a fader of its own in the mixer. It turns the members up and down without moving
their faders, and has mute, solo and automation.

## Recording

1. Choose the track's input: an audio input, a MIDI device, or a rack. A track has one at a time.
2. Arm it with the ring, and set the speaker to **On** or **Auto**. Auto lets you hear the input while the
   transport is stopped or recording.
3. Press `R`. Press `Space` to stop. The take is one step you can undo.

**To record part of the song**, press `R` while it plays, and again where the part ends. The song goes on as if nothing
had happened, so you can do that as often as you like. Each time gives a take of its own.

If you have just changed the tempo of a song with audio, that audio is prepared for it first. The record button then
shows **wait**, and the recording begins by itself, at its beat and in the new tempo. `R` again gives it up.

A note you strike a hair before the count-in ends begins on the first beat, and a pedal you hold by then is in the take.

For latency you can play with, use a small buffer. Effects on the way from this input to the master add to it;
effects on other tracks don't.

On a track where you hear yourself, the notes you hold and the echoes of its effects go on when the song stops,
starts or jumps. `Shift+Space` ends them.

**Recording over an item adds a take to it.** The old take is silent while you record over it. Then you hear the
new one where you recorded, and the old one before and after, with a short crossfade. The older takes are still
there: see [Takes](#takes). To put new items on top instead, choose
**Edit > Preferences… > Record over an item > Layer on top**. A recording that starts before the item, or over a
locked or looped one, always makes an item of its own.

**In a loop**, each pass is a take. You can move the loop or switch it off while recording: each place gets an
item with its own passes. **Punch in and out** records only within the punch range on the ruler.

**To add to a part pass over pass**, a kick first and then the snare, choose **Add to the notes (overdub)** in
the input menu of a track with a MIDI input. What you play joins the notes that are there, and in a loop you
hear each pass from the next one on. All of it is one new take when you stop.

**Notes that another track or a rack sends**, those of an arpeggiator for example, are recorded by the track
they go to, armed and with a choice other than **Not the notes sent here** in its input menu.

**A keyboard into a rack.** Select the keyboard on a channel of its own, and send that channel's MIDI to the
rack's Notes module in the [MIDI routing](#midi). Arm this channel to record the notes, the rack's channel to
record the sound, or both.

### Printing the mix

A master can be armed too. It records what it plays, after its effects and fader, into a lane above the
tracks. Those takes then play beside the live mix, so you hear it twice: press **M** in the lane's header to
silence them, or mute the rest to hear the print alone. Its earlier takes are left out while it records.

## Editing items

An item is a piece of audio or MIDI. While you drag, you see a ghost of the result; the project changes when you
let go.

| Do this | To |
|---|---|
| Click, Shift-click, Ctrl-click | Select, add, add or remove |
| Drag from an empty place, or with the right button | Select with a rectangle, automation points too |
| Drag an item | Move it; with Ctrl, a copy |
| Drag its left or right end | Trim every selected item |
| Drag an upper corner of audio | Fade; Ctrl-click the fade for another shape |
| Alt-drag it | Move the sound inside it |
| Alt-drag its right end | Stretch audio to fit |
| Hold Shift | Ignore the grid, which starts at each bar and gets finer as you zoom in |
| Drag past the edge of the window | Scroll |

| Key | |
|---|---|
| `S` | Split at the playhead |
| `Delete` | Delete |
| `Ctrl+C`, `Ctrl+X`, `Ctrl+V` | Copy, cut, paste at the playhead |
| `Ctrl+D` | Duplicate behind itself |
| `Ctrl+A` | Select all |

Audio items that overlap crossfade by themselves, and stop when you part them. Drag the two corners to change it; a
fade that you set stays.

**Gain** in the inspector makes an item or a clip louder or softer. On MIDI it changes how hard the notes are played,
so how much louder that sounds is up to the instrument. The notes in the editor keep their velocities.

**Automation goes along.** When you move, copy, cut or duplicate an item, what the track's lanes play over it goes too:
the fader, the sends and the plug-ins. It replaces the automation that is already there. On another track there is only
a place for volume, pan and mute, and the status line says what stayed. To leave the lanes where they are, turn off
**Automation follows items** in the **Item** menu; points that you selected in one rectangle with the items still go.
**Delete** never touches the lanes.

**A piece of a MIDI item** plays with the pedal, the bend and the sound that the item had there, wherever you move it.
A pedal that is down where the piece ends comes up, so it doesn't hold the notes of what comes next.

**More in the right-click menu:**

- **Consolidate items** makes one item of several, for each track. Audio is written to a new file with its fades,
  takes and take effects; the track's effects stay live.
- **Heal splits** joins the pieces of a cut item without a new file.
- **Split item at prior zero crossing** avoids a click.
- **Mix to new track** renders the selected items through their tracks into one file on a new, muted track.
- **Render with FX…** prints the effects into the item, as a new take, in place of the old one, or deleting the
  effects afterwards.

What takes a while goes on in the background while you work. The status line says how far it is, and **Cancel** beside it
stops it.

**Item** in the menu bar has the rest: **Export…** saves the raw audio or a MIDI file, **Timebase…** decides
whether an item follows beats or the clock when the tempo changes (audio in beats is stretched), and **Delete take**
and **Keep only the selected take** tidy up.

### Takes

The number on an item is how many takes it has. Click it to hear the next one. **Item > Show all takes** lays
them out as lanes:

- Click a lane to hear that take.
- Drag across part of a lane to use it for that stretch. This makes a **comp**: the item is split there, with
  10 ms crossfades.
- Drag the line between two takes to move the change, or its top for a longer or shorter crossfade. Ctrl-click
  the top for the other shape. The inspector's **Crossfade** sets it for the whole comp; 0 cuts hard.
- Ctrl-drag from a take into the arrangement makes an item of it.

On linked tracks a comp applies to every member. Hold Alt to comp this track alone. If a member can't follow,
nothing changes and the status line says why. The inspector's **Group** row says when members differ.

**Take FX** in the inspector puts effects on a single take, before the track's.

## Timing audio

Select audio items and choose from the **Item** menu:

- **Detect hits** marks the attacks. Drag a mark to make it a stretch marker, and drag that to move the sound in
  time. The pitch stays.
- **Quantize audio…** asks for a grid, from **1/4** to **1/32** with triplets for **1/8** and **1/16**, and moves the
  attacks to it. It marks the grid you chose last. If two attacks belong on one line, the nearer one goes there. The
  status line says how many attacks are not on the grid.
- **Slice at hits** cuts there without moving anything, with short fades.
- **Add stretch marker at cursor** puts one where you want it.
- **Remove warping** goes back to the original timing and keeps the marks.

Several microphones of one kit use the same hits and are stretched as one, so they stay in phase. Select them
all. Items need pitch preservation on.

Tracks that were recorded together also stay in phase when you give their items the same speed or pitch in the
inspector, and when you delete, mute or print one of them later. Steppe knows this of what it recorded itself. When you
import files, it links those that are as long as each other and hold the same sound, and the status line says how many.
For other files, or a project from an older version, select an item of each and choose **Item > Recorded together**. The
row has a check mark while they are linked. Choose it again to part them.

In a looped item the marks and markers are the same in every pass, and you can drag any of them. **Quantize audio…**
also makes the loop as long as a whole number of grid steps, so that it stays in time however often it repeats.
Several looped items are timed together if their audio is equally long.

## MIDI editor

Double-click a MIDI item to open it at the bottom of the window. Double-click an empty place on a channel to
make an empty one of a bar. `Ctrl+E` opens the selected item, `Alt+E` shows and hides the editor.

| Do this | To |
|---|---|
| Double-click empty space | Add a note, as long as the last one |
| Double-click a note | Delete it |
| Drag a note, or its end | Move it, change its length |
| Drag from an empty place | Select |
| Wheel; with Shift, Ctrl, Alt | Zoom in time; scroll in time, scroll the keys, make the keys taller |

| Key | |
|---|---|
| `Up`, `Down` | A semitone; with Shift an octave |
| `Left`, `Right` | A grid step |
| `Q` | Quantize the selected notes, or all |
| `A` | Hear the selected notes through their track; again to stop |
| `Ctrl+C`, `X`, `V`, `D`, `A` | As for items |

The header has the grid (**1/4** to **1/32**, and **1/8T** for triplets), **Snap** and **Quantize**. The button
that names the key moves notes along the scale instead of by semitones. Rows outside the scale are darker, and
notes outside it are outlined in amber.

**To hear a passage of the selected notes**, drag across the bar numbers above them, then press `A`. **Clear**
beside the numbers goes back to whole notes.

### Velocity, controllers and envelopes

Below the notes, drag near a note's start in the **Vel** lane to set its velocity. In the controller lane, drag to
draw, and right-drag or Alt-drag to erase. **Lanes** chooses the controller. For a launcher clip it also has the
envelopes of its effects.

### Finger pressure

With an instrument that responds to pressure, one note of a chord can swell while the others stay. Right-click a
long note and choose **Draw finger pressure**, then draw inside its span. Right-drag erases. The curve goes with the
note when you move or transpose it, and to the key it sounds where it follows the harmony.
[Nobody Moves](../demos/nobody-moves/) is a piece made of this.

### One note of its own

Instruments made with [music code](#music-code) let single notes differ:

- **A word.** Right-click a note and choose **Try a word…**. Pick one, compare with `A` and `B`, and **Apply**.
  **Keep other turns** keeps what the note already had.
- **A knob.** Click **Vel** below the roll and choose a knob, or **Lanes > Turn a knob…**. Drag a note's point up
  or down: it plays that much above or below the track's knob. Double-click clears it. A dot on a note means
  it has a turn.

**Shared** in the title means that other items use the same notes and change with them. Turns are not in MIDI files
or the notation.

### As text, as a list

**Notation** shows the part as text beside the roll, the way agents write it. Edit either one and the other
follows. A mistake is explained under the text and changes nothing.

**List** shows every event with its position, length, pitch and value. Double-click a cell to type.

## Key and chords

Tell the song its key and chords, and everything that names notes uses them.

- **Key, tempo, metre:** right-click in the rows under the ruler and choose **Key change here…**, **Tempo change
  here…** or **Meter change here…**. Type "Eb major" or "F dorian".
- **Chords:** right-click the ruler and choose **Add chord here…**. Type "Am7", "F#7#9" or "C/E". Tab goes on to
  the next bar. A chord lasts until the next one, or until **No chord from here**.
- Double-click a change to edit it, drag it to move it, right-click it to delete it.
- Audio is stretched where the tempo changes and stays on its beats. Set the **Timebase…** of a recording that must keep
  its own speed first.

Notes are then spelled as musicians write them: the same key is B♭ in F major, A♯ in D major, and G♯, not A♭, as the
third of E.

**A part can follow the harmony.** Select its item and set **Follow** to **Key** or **Chords** in the inspector.
From then on it sounds in the song's key wherever that changes, while its notes stay as you wrote them. The piano
roll draws them where they sound, with the written ones outlined; **Written** shows those. **Bake** writes what you
hear into the notes and stops following.

Regions double as sections: name one "Chorus", and agents and the launcher know it.

## Clip launcher

**Clips** above the track list opens a grid beside the tracks. Each row is a channel, each column a **scene**, each
cell a **clip**: a short piece of MIDI or audio you can start at any time. Try a song's parts in any order here
before you decide where they go.

| Do this | To |
|---|---|
| **▶** on a clip, on a scene | Start it, or the whole scene together |
| The small square in an empty cell | Stop the track |
| The dot under **Arr** | Return the track to the arrangement |
| **Stop all**, **Arrangement** | The same for every track |
| Double-click a clip | Edit it |
| Double-click an empty cell | Make a one-bar MIDI clip |
| Drag an item into a cell | Make a clip of it; several fill the cells after it |
| Drop audio or MIDI files on an empty cell | Make clips of them, one in each scene from there on |
| Drag a clip onto the timeline | Lay down a copy |
| Drag a clip to another cell; with Ctrl | Move it, copy it |
| `Ctrl+D` | Copy the selected clips into the next empty cells |

A track plays either its clip or the arrangement, whose items are dimmed meanwhile. A clip starts on the next bar,
or as **Quantize** in its menu says. A playing clip is green, a waiting one has a dashed outline. A clip that can't
start now is dimmed: its track is frozen, or its audio is still being prepared.

The inspector has a clip's length, gain, fades, launch quantize and **Mode**: loop, or play once. A MIDI clip's length is
in beats and follows the tempo. An audio clip of whole beats is stretched when you change the tempo at the start of the
song, any other plays at its own speed. **Take FX…** in the clip's menu gives it effects, or an
instrument, of its own.

**A loop that isn't on the grid** is fixed as [an item](#timing-audio) is: **Detect hits**, **Quantize audio…** and
**Remove warping** are in an audio clip's menu, and work on every selected clip, so that microphones of one kit stay in
phase. **Recorded together** is there too. Double-click the clip to drag its marks, or right-click its waveform to add a
stretch marker. Hold Alt to drag off the grid. The grid counts from the start of the clip.

**A clip carries its key and chords.** Set them in the strip above its notes, or right-click there and take the
song's at the playhead. With **Follow** on Key or Chords it plays in the harmony of wherever it is started or laid
down. Without it the status line tells you when keys differ.

### From clips to a song

**Play it.** Click **Capture** and start clips and scenes as you like. When you stop, the performance is written into
the arrangement, in one step, as you heard it. Capture stays on for the next take; click it to finish. If the
performance can't be written, for example because a locked item is in the way, it is kept: fix what the status line
names and click **Capture** again. If the engine stretched audio during the take (a playrate that keeps the pitch), the
written items sound slightly different, and Steppe says so. To get exactly what you heard, render **Last capture** in the
[render dialog](#rendering).

**Lay it out.** Drag a scene's header onto the timeline, or choose **Insert at playhead** or **Insert at end** in its
menu. **Lay out scenes…** does several in a row, each with its number of bars. Each becomes a section with the
scene's name. Nothing is overwritten: if there are items in the way, Steppe says where.

**Go back.** Right-click a section in the ruler and choose **Capture as scene**. The clips play what the section plays,
also where an item runs over its edge or starts later.

## Music code

Music code makes audio, MIDI and automation from a small program. You can go a long way by changing examples and
turning knobs. The [language](../../skill/guides/music-code.md) has its own guides.

**A first sound.** Choose **Item > New music code…**. **Rain glass** is loaded. Press **Preview** (`Ctrl+Enter`). Turn
**Ring** up until the notes overlap, then try **Edge**. **Vary** plays the same rules with other random choices.
**Create item** writes it to the track. After changes, **New take** adds a take beside the old one.

- Click a note under the code to hear it and jump to the line that plays it.
- **Loop** repeats while you change things. **In mix** plays the part through its track with the rest of the song.
- A control you have turned keeps its value when the code's default changes. Double-click it to follow the code again.
- Drag on a digit in the code with Ctrl to change it by ear. Shift is finer.
- The little keyboard plays the instrument. Lower on a key is harder.
- Close the window at any time; **Resume music draft** in the actions list brings the draft back.

Double-click a written audio item to open its code. A MIDI item opens in the piano roll; its menu has **Edit music
code…**. Move notes there, or the pedal, and the code keeps your changes while you go on turning its controls, as
long as **Keep piano-roll edits** is on. If it can't tell which note you moved, it stops and shows you.

**Songs to take apart:** [Glasshouse](../demos/glasshouse/) (twelve instruments), [A House on the
Water](../demos/house-on-the-water/) (one piano recording becomes a band), [A Show of
Hands](../demos/show-of-hands/) (clapping), [The Stolen Eighth](../demos/stolen-eighth.lua) (a duet in 7/8).

### Make an instrument of it

**Make playable…** turns a named sound into an instrument:

- **New track with piano-roll notes** also writes the phrase as MIDI, for you to change.
- **New instrument track** gives you just the instrument, for your keyboard.
- **Add to rack…** makes it a [rack](#racks) module.
- **Save instrument file…** makes a file to give away. It opens with **File > Open instrument…** or by dropping it on
  the window, and can be played there before anything is added. If the sound uses a recording, the file contains all
  of the audio chosen as **Material**: trim it first if some of it is private.

To change an instrument that is already on a track, open its **FX** window and choose **Code…**. **Update voice** changes
the sound and leaves the notes, effects and routing alone. Keep the names of controls that are automated.

**A project with its instruments.** Someone who opens your song also needs its instruments. Choose **File > Project
instruments… > Collect for sharing**, tick what to send, and send the whole project folder. They open the project and
choose **Bring into this studio**. Recordings you did not tick may still be in the media folder. **File > Collect
recordings…** brings in those of the tracks that lie outside it.

### Start from a recording

Right-click an audio item and choose **Make music from audio…**. **Examples** has different things to do with it:

| Example | What it makes |
|---|---|
| **Turning tape** | A tape you can start anywhere, reverse and bend |
| **Follow the hits** | A bass line in the rhythm of the recording |
| **Pocket kit** | Eight pads from its attacks |
| **Lintel** | Strings that ring along with it |
| **Pollen** | A cloud of tiny pieces |
| **Afterimage** | A keyboard sound from the tones in a quarter of a second |

**Material** chooses another recording. Code hears the original recording, without the item's stretching, fades and
effects; consolidate the item first to include those. A take remembers the audio it was made from.

**Answer a player.** Right-click a MIDI item and choose **Answer with music code…**. The program reads the notes and the
pedal and can play around them.

**When the original changes**, scores that use it keep their old copy until you say otherwise. Right-click the item and
choose **Scores using this recording…**, or click the score count in the piano roll, and tick the ones to update.
**View > Music scores…** finds any score in the song, also the ones sounding **At playhead**. Right-click a control
in a score and choose **Set in other scores…** to change it in several.

### Look inside a sound

Right-click a note under the code to see how it is made, step by step, from the oscillator to the output.

| Key | |
|---|---|
| `Space`, `D` | Hear the selected step; hear the finished note |
| `B` | Hear the note without this filter or saturation |
| `A`, `B` on a sum | Leave out one side |
| `Z`, `[`, `]` | Look closely; move earlier, later |
| `W`, `K` | Show the step's connections; find its knobs |
| `F` | Try another waveform or filter in its place |
| `Enter` | Go to the line that made it |

With **Harmonics**, `F` opens the levels as bars you can draw. **Use in draft** keeps a change, Escape drops it.

### Draw automation with it

Right-click an automation lane and choose **Draw with music code…**. **Make room** lowers a track when a voice comes in:
choose the vocal as **Material**, set **Depth**, and press **Preview mix**. The dotted line is the original curve.
**Draw item** writes the points; **Detach code and keep points** leaves them as ordinary automation.

### Keep code for other songs

**Library… > Save current draft…** stores a score as a `.lua` file with its settings. In another song, **Open copy**
starts from it, and **Insert functions** takes only its instruments: everything above a line that says `-- @example`.

## Racks

A rack is a modular synthesizer that plays into a channel, or an effect that tracks send to. Click **Racks**, then
**+**. Choose something under **Patches**: **Generative** ones play when you press Play, **Instruments** need notes,
**Effects** need a send. [Recipes](rack-recipes.md) build patches from nothing, and the [module
reference](../../skill/generated/rack-modules.md) lists what there is.

| Do this | To |
|---|---|
| Type over the empty space, or double-click it | Add a module there |
| Drag from jack to jack | Connect them |
| Drag from a jack onto nothing | Pick a module that arrives connected |
| Drop a cable on a knob | Move that knob with it; drag the ring for how far |
| Drag a cable off its input | Move it; let go on nothing to remove it |
| Right-click a cable | See where it goes, set its amount |
| Drag a knob; with Shift; double-click | Turn it; finely; reset it |
| Right-click a knob | **Show lane**, **MIDI learn…** |
| Middle-drag, or Space and drag | Move around |
| Ctrl-wheel, `Home`, `Ctrl+0` | Zoom, show everything, 100% |

Cables have a colour for what they carry: audio, pitch, gate, control voltage, phase. One that closes a loop is
dashed and is a sample late. Hover a module to see only its cables. **Tidy up** lays the rack out from left to
right.

- **Out** plays into the rack's channel. It can also send to a buss or a master in the routing matrix.
- **In** receives sends from tracks, which makes the rack an effect.
- **Notes** plays its channel's MIDI, or another's, or a keyboard. Each note is a voice of its cables.
- **Transport** is the song's clock.
- **Align** delays faster parallel audio or control lanes to match the slowest connected lane.
- **Plugin…** puts any CLAP or VST3 in the rack. Drop a cable on it and pick a parameter. A parameter that takes no
  modulation of its own, as in every VST3, gets an envelope, and the cable moves it around the envelope's value. A
  plug-in that listens to a second signal, such as a ducker or a gate, has **Key L** and **Key R** for it.
- **Macro** knobs also appear at the top of the channel's **FX** window, named after what they turn.

The mixer compensates each rack output separately. Inside a rack, parallel cables keep their timing.
To mix a dry signal with a delayed plug-in, patch the dry cable into **Align** input 1 and the plug-in output into
input 2. Take outputs 1 and 2 to your mixer. Align delays the dry signal by the plug-in’s reported latency and
shows the delay beside lane 1. Use a separate lane for each signal you want to align. Cables sharing an input
are summed before Align sees them. Deliberate echoes and reverb tails stay intact.

When a rack adds latency, its status bar shows the total in samples and milliseconds. Hover over a module,
lane or output for details. The mixer compensates the processing delay of Spectral Cut, Spectral Trail and
Imprint across tracks. Adding **Fine Delay** on another track to compensate for the same delay shifts it twice.

A rack starts afresh at each play and seek, so it sounds the same every time. A loop doesn't restart it. While you play
into one, only its sequencers and clocks begin again: your notes and its tails go on. To end them, press Stop once more.

**Keep what it plays.** Right-click a module with pitch and gate outputs and choose **Capture notes to track…** to get
a MIDI item. The item remembers its rack: **Linked captures…** shows when the patch has changed and renders it again.
Notes you have edited are not overwritten.

**Keep the patch** with **Save rack as patch…**. It appears under *Yours*. The project itself keeps a copy of every
module it uses, so it opens elsewhere.

**Your own modules.** Right-click a module, choose **Make editable copy** and then **Show source**.

Some modules can run at four times the sample rate, for cleaner distortion. **Split Rail** shows how to do that for a
chain of them.

## Plug-ins

Click **+** beside **fx** to add a [stock effect or instrument](../specs/stock-plugins.md),
or a CLAP or VST3 from another maker. Search for what it does, such as *piano*, *oboe* or *equalizer*.
Steppe looks in the standard folders of your system and in `CLAP_PATH` and `VST3_PATH`. If two copies have
the same id, it uses the first, Steppe's own before others.

**fx** opens the chain. Drag plug-ins to reorder them, Ctrl-click to select several, and use **<** and **>** to go to
the next track. In the mixer, right-click a plug-in to rename, duplicate or delete it, or Alt-click to delete it. A
bypassed one is dimmed and struck through.

- `Space`, `R`, undo, save and the other keys for the whole app also work in a plug-in's own window, except those the
  plug-in uses itself.
- **MIDI** binds a plug-in's parameter to a [controller](#midi-controllers).
- **Save chain…** stores the whole chain for the Browser.
- A plug-in that makes notes, such as an arpeggiator, plays the instrument after it. **MIDI out** chooses whether its
  notes replace the ones it heard or join them.
- **Presets** has what came with the plug-in and what you saved. For one from another maker it also has the presets in
  its own library, such as `.vstpreset` files. Type part of a name or a group to find one.
- **In parallel with the one above**, in the menu under a plug-in's name, lets both hear the same sound and adds up what
  they play.
- **Oversample 2×**, **4×** or **8×**, in the same menu, runs a plug-in at so many times the song's rate, for cleaner
  distortion. It takes that much more work and adds a little latency.
- **Rest while it hears nothing**, in the same menu, leaves a plug-in out where nothing comes in, no key is down and it
  has nothing left to play, which saves its work. The plug-in has to say when that is. The stock plug-ins do and other
  CLAP plug-ins can; VST3 has no way to. An LFO of its own may stand still meanwhile, by as much in an export as in what
  you heard.
- A mono plug-in hears both sides mixed and plays on both.
- A surround plug-in plays left and right only until the others are connected, and its row says so. **All 6 channels**,
  in the menu of its **pins** button, gives the channel as many as the plug-in has and connects them. On a take or an
  input it connects those the file or the input has. In a rack they are the voices of its **In 3+** and **Out 3+**; the
  modules **Pack** and **Unpack** join and split them.

**If a plug-in crashes.** The FX window shows under each one's name where it runs. Click there to choose for that one.
**Edit > Preferences… > Third-party plug-ins run** chooses for all the others, from the next time they are loaded:

| | |
|---|---|
| **In the app** (default) | Fastest. A crash can close Steppe |
| **In a shared bridge process** | All in one helper process. A crash stops those, and the song plays on |
| **In its own process** | A crash stops only that one. Each needs a little more time |

A plug-in that fails is marked red. A failed effect lets the sound through, a failed instrument is silent. **Restart**
tries again. If it fails during a render, the render stops, so you never get a file with something missing.

### Stock plug-ins

For a recording, start with **Rill** to align the microphones, **Cirrus** to balance
frequencies and **Undertow** to even out levels. Use **Scree** for a sharp sound that moves
around, **Ibis** to control spill and **Meridian** to compare passes. On a send, try
**Estuary** for echoes or **Cavern** for a room. All start at the song's sample rate.
Where a plug-in offers oversampling, you turn it on yourself.

On the master, use **Kestrel** to bring the level down around a peak or
[**Cornice**](../specs/cornice.md) to round the peak itself. Put Cornice last
and leave the master fader at 0 dB. Items placed directly on the master play
[after its effects](../specs/engine.md#the-graph). To put a stereo mix through
Cornice, place it on a track that feeds the master.

Cornice adds **one sample** of latency. By default the curve starts to
bend at −9 dBFS and **Ceiling** is set to −1 dBFS. The ceiling is an upper
bound. Even a heavily driven mix can peak a few tenths of a decibel below
it. Raise **Drive** to hear a sustained sound thicken. Widen **Shoulder**
for a gentler attack and a softer top when driven. Narrow it to keep more
of the snap of a drum.

Drag the white curve for Drive, the violet joint for Shoulder or the blue
line for Ceiling. Scroll over a control to adjust it. Hold Shift for finer
moves. Double-click to reset it. Press **D**, **C** or **S** to focus a
control, type a number and press Enter. Escape cancels. Tab and Shift-Tab
move the focus, the arrows nudge, Page Up and Page Down take larger steps
and Home resets.

The dots on the left show where recent peaks landed. On the right, the
amber tips show how much came off each peak. Hold and drag there to
inspect a moment while playback continues. The readings are sample peaks.
Cornice also checks between samples, even when both samples are below
the bend. Check the final file with **Meridian** after changing the sample
rate or encoding it.

For a part, try **Linden** for acoustic pianos or **Firefly** for electric keys.
**Cairn** puts a drum kit under the fingers, **Strata** a bass. The
[orchestra](../specs/stock-plugins.md#orchestra) includes both solos and sections.
Try **Flint** for tuned percussion and rolls, or drag a bow across the cymbal in [Rime](../specs/rime.md#playing-the-surface).
To play a recording of your own, drop one sound into **Moraine** or arrange a set
of sounds in **Shoal**. A plug-in retired from the browser still opens and plays
in a [saved project](../specs/session-readers.md).

### Finding a ring with Cirrus

1. Play the passage. The white line follows the sound. Give the bass a second or two
   to settle. Press **P** in the editor to hold the trace. Playback continues.
2. Point near the offending peak and press **A**. Cirrus puts a bell on the peak,
   with gain at zero. Press **S** to hear just that region. Wheel over the dot to
   change its width. **Shift+A** moves the bell to another peak under the pointer.
3. Press **S** again and pull the dot down. Hold **Alt** as you drag to stay on one
   axis, **Shift** for finer moves. Try **Delta** to hear what you took out.
   **Esc** returns to the mix. **P** releases the trace.
4. If the ring only flares on some notes, set the gain back to zero and press **D**.
   Drag the range handle down for the deepest cut you want. Lower **Threshold**
   until the curve dips on just those notes.

Click and drag on empty space for a bell, **Alt** for a shelf or **Alt+Shift** for
a cut. Wheel on empty space to zoom and press **Home** to see everything again.
**Ctrl**-drag a box to move several bands together. On a Mac use **Cmd** for **Ctrl**.

From the keyboard, **N** makes a band and **Tab** visits the bands from low to high.
Press **F**, **G** or **Q**, type a value and press **Enter**. For 2,500 Hz type
`2.5k`. The arrows move a semitone or a decibel, **Shift** and an arrow a cent or a
tenth of a decibel. **B** bypasses a band, **Delete** removes it and **H** shows
the shortcuts.

## Mixing

### Console

Every channel and buss ends in an encoder, and every buss and master begins with a decoder: curves by Airwindows
that let tracks lean on each other as on an analogue desk. **Encode** and **Decode** at the top of the mixer choose the
curve for the project. **None** is a plain sum. Any two can be combined. Quiet passages keep their level, so what you
compare is how loud, dense ones sound.

### Pan

Right-click a pan for its mode:

- **pan** balances a stereo track and places a mono one.
- **dual pan** places the left and the right side separately.
- **pan and width** also narrows or widens. Below 0% the sides are swapped.

Automation of a control that the mode does without is kept, and heard again when you switch back.

The **pan law** in the same menu, or for the song in the **Project** menu, says how much the middle is turned down
compared with the sides. At 0 dB, the default, a centred track keeps its level through every buss. **Gain
compensation (boost pans)** raises the sides instead.

### Freezing

**Freeze** in a track's menu prints its items and effects to a file and releases its plug-ins. The fader, pan, mute
and sends stay live. **Unfreeze** brings the plug-ins back to change something. Neither changes the timing of the mix.

A sidechain, and notes that other tracks send in, are printed too. Change the kick afterwards and a frozen
bass still ducks to the old one, until you unfreeze and freeze it again. A send before the effects goes on too, if the
track had it when you froze it.

A track can't be frozen while it is armed, while a track that feeds it is armed and monitored, or at a playrate other
than 1. Tempo and metre are locked while a track is frozen. An effect with random behaviour will sound the way it did
when it was printed.

## Routing

**out** on a track, or `Alt+R`, opens the matrix: sources on the left, destinations along the top. It has four pages.

- Double-click a square to connect. Crossed-out squares can't be, and hovering says why.
- Ctrl-click and Shift-click select more. A row's or column's name selects all of it.
- **Add**, **Remove** and the controls below act on everything selected.

### Audio

A dot is a send. Under the grid are its level, pan, polarity, mute and its tap: after the fader, before it, or before
the effects, where it takes what goes into the first one. A track's own output is a square too. Rack **Out** modules have a row under their channel and can send to
busses and masters; **In** modules are columns.

In the mixer a strip lists its sends. Alt-click one to remove it.

### MIDI

Sends notes from a track or a rack's **Note Out** to other tracks and to racks, with an optional change of channel. Use
it to play two instruments from one part, or a rack from a keyboard. A send after the effects carries what an
arpeggiator plays.

A Notes module hears its rack's channel unless its menu says otherwise. **Hear MIDI sends** adds what others send there.

### Hardware MIDI

Connects keyboards to tracks and tracks to synthesizers. To play a device from your keyboard, go through a channel.

Right-click a device's name for **Timing offset…**, if it plays early or late, and for **Reset notes on stop**. If a
synthesizer has to get its notes earlier than Steppe can compute them, all audio waits for it, which you will
notice when monitoring. These settings belong to your computer, not to the project.

A device plugged in while audio runs is used after **Restart audio**.

### Hardware Audio

Connects the device's inputs to tracks and masters to its outputs. **Split into L/R** in a header's menu gives access to
single channels. An outlined **M** marks a mono connection.

Use another master for headphones or a second pair of speakers: right-click an empty place in the mixer and choose
**Master**. It is silent until you choose its outputs.

## Automation

**env** on a track lists its volume, pan and mute, and those of its sends. For a knob of a plug-in, right-click it and
choose **Show lane**. **wet** and **Bypass** in the FX window have the same menu: draw a bypass to put an effect on one
word or on the bridge. Click the lane to add points and drag them. While a lane has one point, its fader or knob goes on
setting the level. From the second point on, the curve plays and the fader follows it.

To record moves, set the lane's mode and move the control while the song plays:

| Mode | |
|---|---|
| **touch** | Writes while you hold it. When you let go, the old curve returns |
| **latch** | Writes from your first move until you stop the transport |
| **write** | Writes from the start until you stop, also what you don't move |

Behind the place where you stop, the old curve is as it was. You hear your hand while you write, not that curve. A knob
in a plug-in's own window works the same way. A MIDI controller can't tell when you let go: half a second without a
move counts.

The lanes of a take's effects are on the item's track. They play only where that take does, and go along with its item.

## Modulation

Modulation moves a control around its value: a filter by an LFO, a pad's volume by the kick drum. The value and its
automation stay as they are.

Right-click a fader, a pan or a plug-in's parameter and choose **Modulate**:

- **LFO** and **Random** move it by themselves.
- **Macro** gives you one knob for several things.
- The name of another track makes it follow that track's level.

Steppe builds what is needed in a rack named **Modulators** and connects it. A violet bar beside the control shows how
far it moves; drag the bar to change that. **Show modulation source** opens the rack, where you set the speed or
replace the LFO with anything that has an output: cable it into the **Mod Out** module. **Remove modulation**
disconnects it.

A violet **~** marks what is modulated. If nothing moves, the menu says why. A track can't follow itself or a track it
feeds. A plug-in's parameter that doesn't support modulation gets an automation lane first; switches can't be
modulated.

Copies of tracks, items, clips and plug-ins keep their modulation. A copied plug-in keeps its automation and
its sidechain too.

## Rendering

**File > Render…** (`Ctrl+Alt+R`) sets up a render. **File > Mix** does it again with the same settings. They are kept in
the project; **Save as default** uses them for new ones, and **Presets** has common targets: streaming, CD, podcast,
stems, a game loop.

**What to render**

| | |
|---|---|
| **Master mix** | The song. With several masters, choose which |
| **Stems** | Each ticked track as its own file: without the master's effects or through them, after the fader or before |
| **Regions** | Each region as a file; **Matrix…** chooses tracks for each |
| **Plays** | The arrangement, the last captured performance as you heard it, or the clips playing now |
| **Version** | The song as it is, another branch, or any earlier step. The window then lists what is in that one |
| **Range** | All of it, the selection on the ruler, or from bar to bar. A tail lets reverbs ring out |

**The files.** One render can write up to four formats: WAV, AIFF, FLAC, MP3 and Ogg Vorbis. **Choose folder…** sets one
folder for all your projects. **Tokens…** builds names: `{project}/{project}-v{version}` makes a folder for each song.
**If the file exists** asks, overwrites, skips or adds a number.

**Loudness.** Normalize to a loudness or a peak, with the usual platforms' targets in the list. **Only turn down** never
makes it louder. **Same gain for every stem** keeps the balance between stems. **Limit true peak** works on its own too.
When you set a target, the finished files are measured, and the result says whether they pass.

**Plug-ins at the quality they have for files**, under **Processing**, tells them that a file is made. Some synths and
amps then use a better quality than while playing. The mix can sound a little different from what you heard, and a
frozen track keeps the sound it was frozen with.

**Seamless loop** folds the tail into the beginning. **Metadata** fills in titles, a cover and markers. **After render** can
put the files on new tracks. **Add to queue** remembers the project as it is now; **Queue** renders the list.

A stem is what a track contributes on its own. Because the console makes tracks affect each other, stems don't add up
to the mix exactly, except with the console on **None**.

## MIDI controllers

Right-click a fader, a pan, a button or a rack knob, choose **MIDI learn**, move something on your controller and click
**OK**. The menu then shows what it is bound to, and the same dialog removes it. This is saved in the project.

- **Soft takeover** waits until your knob reaches the current value, so that nothing jumps.
- Endless knobs need one of the three **Relative** modes.
- A pad or button switches on each press. In **Absolute** mode it is on while you hold it.

Moves can be recorded as [automation](#automation).

An action can be bound too: select it in the actions list (`?`) and press `Ctrl+L`. Some follow a knob, such as the volume of
the selected tracks or the last knob you touched. Action bindings are yours and work in every project.

## Other machines

### Follow one

Right-click the tempo and choose what the other machine sends: **MIDI clock**, **MTC** or **LTC**. **Sync settings…** says
where it arrives. Steppe then starts, stops and jumps with it, and adjusts its speed to stay in time without
changing the pitch. The tempo reads **EXT**: green when locked, red when nothing arrives.

- MIDI clock has no idea of absolute time. **Follow the master's tempo** plays the song at its tempo; without it, only
  start, stop and position count.
- MTC and LTC use the project's timecode, **Project > Timecode…**: its frame rate, and the time at its first beat.
  Picture work often starts at 01:00:00:00.
- **Offset** plays earlier or later. **When the signal stops** can keep going for a few frames, for bad tapes.

**Record with it:** press `R` while the other machine stands still. The record button shows **wait**, and song and
recording begin when the machine starts, without a count-in. `Space` begins at once, `R` again gives it up. The take is
stretched to the project's own tempo, so it stays with the song.

Nothing is rendered in advance while Steppe follows, so a heavy song may need a larger buffer. Renders are not affected.

### Lead one

In the routing window's **Hardware MIDI** page, right-click an output and turn on what it should get:

| | |
|---|---|
| **Send clock** | The tempo |
| **Send transport** | Start, continue, stop |
| **Song Position Pointer** | Where to start |
| **MTC** | Timecode |
| **Clock while stopped** | Keeps devices running at the tempo |

**LTC output** in **Sync settings…** sends timecode as sound on an output of your choice.

All of it leaves together with the audio it belongs to. Nothing is sent during a count-in.

## Agents (MCP)

An AI agent can work in the same project as you. It sees tracks, notes and measurements, and whatever it does is a
step in the same history. It can also work on a branch, which you listen to and merge, or throw away.

### Connect one

**Help > Connect an agent…** sets up Claude Code, Codex, Hermes, Antigravity or Pi. Choose one, look at the command
and click **Connect**. It also links the Steppe skill, which explains the project's structure and languages to
the agent. It doesn't matter which you start first: the tools are always listed, and work while Steppe is open. If
you want them out of an agent's way, switch the server off in the agent's own settings.

For another client, **Help > MCP server…** has the paths and the JSON to paste, and **Help > Download skill…** a copy of
the skill. In a build tree:

```sh
claude mcp add -s user steppe -- "$PWD/build/release/mcp/steppe-mcp"
ln -s "$PWD/skill" ~/.claude/skills/steppe
```

On macOS, move Steppe to Applications first.

- A second copy of Steppe needs a name: `steppe --instance NAME` and `steppe-mcp --instance NAME`.
- For a local model behind a harness, allow 32k tokens of context or more. `llama-server` needs `--jinja`.
- `--tools all` lists every command as a tool of its own. The default lists the common ones, and the agent finds the
  others with `describe` and runs them with `exec`. All of them are in the [command
  reference](../../skill/generated/engine/index.md).

### Without the window

```sh
steppe-engine --mcp                        # the same commands, no window
steppe-engine play song.json --seconds 10  # play a project
```

Closing the connection ends a recording but doesn't save the project. Save first, or recover it afterwards with
`project.recover`.

If an answer gets lost, look at the project before repeating an edit: it may have been made.
