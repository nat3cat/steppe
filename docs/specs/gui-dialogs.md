# Dialogs: files, rendering, settings, help

What the dialogs promise around a project, and what keeps it right: leaving and opening
one, templates and recovery, safe loading, crash reports, rendering, preferences, the
audio device, sync, and connecting an agent. Their code is in `daw/gui/app/`. What to
do in them is in the [manual](../guides/manual.md). The loop, the status line and the
settings files are in [gui](gui.md).

## What every dialog keeps

- **It says what went wrong in its own words**, chosen by the error's code, its path and
  what was asked for, never by comparing or showing a message written for callers of
  commands. The full error goes to the log. An error without words of its own is shown
  as the engine's sentence, with names for ids. For rendering and the audio device a
  test walks the codes, so a new one without words fails.
- **A native dialog answers later**, on this thread, through `NativeDialogs`. The answer
  is dropped with a notice when the project was replaced meanwhile, and silently when
  who asked is gone.
- **A setting is saved first, then applied.** One that cannot be saved changes
  nothing.
- A dialog that shows the session or the engine follows it while it is open, also when
  an agent changes it.
- What can lose work has Cancel, or the harmless answer, in focus.

## Leaving a project

New, Open, a template, a recovery and Quit take the project away. `UnsavedWork`
(`daw/gui/app/shell/unsaved_work.h`) decides what would be lost and asks; `FileActions` does
the rest.

1. **What is still being made is finished.** A recording and a pass that writes
   automation stop through `transport.stop`, and a launcher capture is committed as
   turning Capture off would commit it. When the stop fails, the action ends there.
2. **What is unsaved is asked about**: Save, Don't save, Cancel. Unwritten music code
   and automation, and a launcher take that could not be committed, are named, also when
   nothing else is unsaved. Then there is nothing to save, and the buttons are the
   action's own verb and Cancel.
3. **The answer counts only for what was asked.** It belongs to a project, a version, a
   branch, a kept take and a music draft. If any of these changed while the question or
   a file dialog was open, or a recording or a pass began, it is asked again, even if somebody
   saved in between. If the project was replaced, the action is given up.

- A take whose commit was undone was declined on purpose and is not counted.
- Quit is held back by an open popup only when something would be lost.
- An offscreen or counted run asks nothing, but still ends its recording, pass and capture.
- Open is the only action with a file dialog in between, so it asks again after it.
- **A save that is still under way** ([Files](#files)) is asked about too. Save waits for
  it and then goes on, if nobody worked on in the meantime; when it fails, the project
  stays. Don't save cancels it. The answer to a later question takes the place of an
  earlier one.

`daw/gui/tests/test_file_actions.cpp` holds all of this.

## Files

- **A project has a folder of its own.** Save as "Song" writes `Song/Song.json` with its
  `media` beside it, next to the current project's folder and never inside it. An
  existing project is refused ("save as gives each project a folder of its own").
- Open and Save as begin in the project's folder, else in the app's media folder in
  Documents. Any other can be chosen.
- **A first save and Save as go on in the background**
  ([session model](session-model.md#media)). The status line says how far they are, File >
  Cancel save stops them, and until they are over the project stays as unsaved as it was.
  Save in the project's own file is immediate, also meanwhile.
- **Import** and a drop are the same: one file goes onto the selected track, each of
  several onto a track of its own, at the playhead that is shown, in one undo step. Only
  a drop says where. Files are read in the background. A long one is in the status line
  until its item appears, and can be cancelled there. What can be imported is one list
  (`engine::importTypes`), which the dialog and the browser show.
- **A MIDI file asks only what it leaves open** (`import_question.h`), once for all files.
  One with several parts: a new track for each, named after it, or everything on one
  track. One at the start of an empty project, at another tempo or metre than the
  project's: whether to use the file's, on unless someone has set the project's.
  Otherwise nothing is asked, and the status line says that the file's tempo was left.
- **Collect recordings** checks first ([project transfer](project-transfer.md)), then asks:
  how many files, how large and where to, and by name what stays behind and why. If
  something changed since, it checks and asks once more. A project without a file is saved
  first. The check and the copy are jobs in the status line.
- A save that could not keep everything, such as a plug-in's state it could not read,
  lists it.
- **What opening changed is said before a save writes it.** The warnings of
  `project.open`, and of a template, a recovery or the project given at the start, are
  one message over the window: settings a newer version wrote and this one left out (one
  sentence with their number), branches that did not fit, a mix that is louder than it
  was. It is in sentences without commands or places in the file
  (`warning_words.h`). A project that opened as it was saved says nothing, and one of a
  newer version of which nothing was lost says so in the status line only.
- **Missing audio files are named** in that message, with Find…. It asks for a folder and
  looks there and below it for every file that is missing
  ([project transfer](project-transfer.md#finding-missing-recordings)), in the
  background. What is still missing then is listed, with another try. A file with the
  right name and other audio is used only when the person says so. File > Find missing
  audio… lists what is missing at any time.
- **Templates** of projects and tracks are kept by name. A name in use is asked about
  once more. A project from a template is new and unsaved, with its own copy of the audio.

**Recovery** ([ADR-0078](../decisions/0078-unsaved-recovery.md)).

- Unsaved work of earlier runs is offered at the start, and a newer autosave or left-out
  recordings also after opening their project. Nothing is ever opened unasked, and Later
  loses nothing.
- What is offered belongs to the project it was found for, by its generation and file.
  After another one was opened its buttons do nothing but say so.
- An autosave is named by its file, so saving first, which the question before it may
  do, does not lose it.
- What was recovered stays unsaved until it is saved.
- Deleting asks once more.

## Before a project loads

A plug-in that a crash report points at is asked about before the app loads a project, a
template, a session or an autosave that uses it (`daw/gui/app/shell/safe_load.h`). What makes a
suspect, and what the engine answers, is in [diagnostics](diagnostics.md#safe-loading);
what the three choices do is in [session-plugins](session-plugins.md#loading-one-differently-for-this-run).

**Nothing reaches the engine until every question is answered.** The check only reads.
Then, in this order:

1. The overrides are set, all or none. One that fails sets back those that this open
   changed, and only those: one that held already belongs to an earlier answer, and
   setting it back would restart that plug-in in the project that stays open.
2. A plug-in answered "normally" has its reports settled.
3. The project is opened. If that fails, the overrides are set back and no choice is
   remembered. The settling stays: the user's word still holds.

- Cancel at any question changes nothing.
- A check that cannot be made never stops the load, which then gives its own error.
- What was checked is what is loaded: a file by its hash, an autosave by its file.
- An edit, a capture or a music draft begun while the question is open sends the whole
  action back to [the question about unsaved work](#leaving-a-project), and the load is
  checked again after it.
- **A remembered choice holds for one exact build** of a plug-in. Another build is asked
  about. A remembered "separate process" or "disabled" is applied without a question and
  said once. A remembered "normally" does not outlive a new report.
- A stock plug-in is our own fault, so it is offered only disabled or normally.

*Known limits.* Only the heads of the branches are checked, so an undo to an older step
can load a suspect. A template is loaded by name and could change after its check. A
project named on the command line is opened before there is a window to ask in.

## Crash reports

- **The banner** under the transport says once, at the start, that an earlier run of the
  app ended unexpectedly. It blocks nothing. Dismiss acknowledges the reports it covered
  and deletes none.
- **The viewer** (**Help > Crash reports…**) shows every report and every run that left
  none. Opening it acknowledges nothing. A kind it does not know is shown as far as it can
  be read.
- It says how far a report can be trusted. One that a plug-in's own process wrote could be
  the plug-in's doing: a clue, not a proof.
- **Nothing is sent.** Save a copy, to a place the user chooses, and the text of Copy
  summary are the only ways out of the folder.
- Deleting takes a second click.

The words are in `daw/gui/app/help/crash_report_text.cpp`, what the facts mean in
[diagnostics](diagnostics.md#reports).

## Render dialog

It is a form over `render.settings` and `render.dry-run`; what a render does is in
[render](render.md). It edits a copy (`daw/gui/app/render/render_settings.h`).

- **The project changes only with Render or Add to queue**, by one "Render settings" step,
  and only when something is different. A dialog that was closed leaves nothing behind, and
  holds no version in memory.
- The version, what is ticked in another version than the current one, the ticked regions,
  what Plays and an answer to "Ask" are for this render alone and are not saved.
- **The dialog shows the version that is chosen**, another branch or an earlier one: its
  tracks, masters, regions, bars, length and sample rate
  (`daw/gui/app/render/render_version.h`). What is ticked is ticked there too where it is
  the same object, and is as it was when the choice goes back. The settings stay the
  project's. Where that version has other ones of its own, those shown are sent.
- **It follows the project while it is open**, and a chosen branch. What was edited stays,
  and so does the keyboard, also on its cell of the matrix. A branch that is deleted stays as
  the version it had last, and gives the files its name.
- A setting that comes from the user's defaults and not from the project is shown
  quieter. One that is turned off here is written as off if the defaults have it, also if
  they were saved from this dialog.
- **The preview is `render.dry-run`** of what Render would send, shortly after the last
  edit. Nothing is asked while nothing changes, except that a capture still running is
  followed.
- **A refusal is said once**, on the red line. That of the preview stays through those of
  actions, since it still stops the render. "every refusal reads in the dialog's words"
  and "every not-as-heard reason has the dialog's words" keep the two lists complete.
- A field with text that is no value says how to write one, changes nothing, and stops
  the render until it is put right.
- **Plays** chooses a [performance](render.md#a-performance). The last capture is played
  on the version it was made on, which is then the one shown, and is not offered at
  another sample rate than that version's. A performance has a range of its own and no
  seamless loop.
- A damaged preset is offered as damaged, so that it can be deleted.
- **One render runs at a time**, as a [job](command-bus.md#jobs) that goes on when the
  dialog is closed. **File > Mix** is `render.mix` without arguments: what the project says.
- With several masters each gives a file.
- The folder is one for all projects ([ADR-0055](../decisions/0055-render-settings.md)).

## Preferences

`preferences.json` holds what is the user's and not a project's
(`daw/gui/app/settings/preferences.h`). `PreferencesStore::change` is the only way to change it: it
checks, saves, and then tells the engine what is different. A value out of range changes
nothing. A setting that the engine refuses is kept, and its row says why.

- A member that is missing has its default, so older files load as they are. One that is
  wrong has its default too and is named, and the others count.
- **What an agent sets for a run is not saved.** Recording over an item shows what the
  engine does now (`record.set`).
- What a setting means is said where it is defined: threads and scheduling, locked memory
  and idle states in [realtime](realtime.md#what-the-process-asks-of-the-system), where
  plug-ins run in [session-plugins](session-plugins.md#where-a-plug-in-runs), takes in
  the [manual](../guides/manual.md#takes).
- **A setting in force is never out of sight.** Advanced is closed at first but opens by
  itself when one of its settings is not at its default. A setting for Linux alone is
  hidden elsewhere, unless it is on.
- A setting that waits for the next start of the engine says so. None restarts playback.
- The transport bar's place is saved with the [design](gui.md#designs-and-colour), MIDI
  ports with their [settings](devices.md#settings-of-a-port), and the sync wiring and the audio device by
  their own dialogs.
- Offscreen runs neither read nor write the file.

## Audio device

The choice is saved, then a running engine restarts with it, and so does one whose start
failed. A stopped one stays stopped (`daw/gui/app/settings/audio_device.h`).

- **A device that is missing at the start is not forgotten.** The app starts on the
  defaults and says so, and the saved choice stays shown as not found. A restart keeps
  that fallback, so changing the buffer meanwhile does not stop the audio.
- **When nothing starts, the dialog opens** and says why: a person who started the app
  from a menu sees no log.
- **Refresh stops the audio for a moment.** PortAudio lists devices anew only when nothing
  holds it. So it is refused while recording, and while a capture is armed or runs.
- MIDI devices that were plugged in or out are used from the next start. The status line
  says so once a run.
- **An error's words depend on its [code](devices.md#when-it-doesnt-start) and the audio
  system**
  (`audioErrorWords` in `daw/gui/app/settings/audio_words.h`): what happened, and what to do next
  where that is not plain. Another audio system is suggested only when there is one with
  devices. ASIO reports an interface that is absent as a refused rate, so its words ask
  about the connection too. "each start error reads as the dialog says it, per audio
  system" walks every code that `engine.start` can answer.
- JACK is the default on Linux and the system's own elsewhere; on Windows that is WASAPI
  before ASIO.

## Timecode and sync

- Each control is one command: `project.set {timecode}`, which can be undone, or
  `sync.set`, which is the user's wiring and cannot. A refused value is said and changes
  nothing.
- Every change of the wiring is saved in the preferences and applied at the next start,
  also one that an agent made.
- A port or channel that is saved and not there now stays shown, marked as missing, with
  what is used instead.

What following and leading do is in [sync](sync.md) and the
[manual](../guides/manual.md#other-machines).

## Help: the skill and agents

The app has no agent of its own. One connects through [MCP](command-bus.md#mcp) and uses
the same commands, history and branches as the person at the window ([ADR-0005](../decisions/0005-gui-and-windowing.md)).

**Download skill** copies the skill to a folder, **Download skill link** links it so that
it follows updates (`daw/gui/app/help/help_support.h`).

- What is there already is replaced only after a click on Replace, and only when it is
  a skill. The new one is prepared beside it first, and the old one comes back if the
  last step fails.
- A link is removed as a link. Nothing ever deletes through one, on any platform: on
  Windows it is a junction, which needs no administrator.
- A copy never goes into its own source.

**Connect** runs the harness's own command and links the skill into its folder.

- **It replaces no skill and no registration** that is there. Where a harness's own
  command would, its list or file is read first. Only Antigravity's updates an entry.
- The command is shown and can be copied, also when the harness is not found.
- The child runs off this thread with a time limit, bounded output, and its whole process
  tree is ended with it. Arguments are never put together into a shell line.
- The harness is looked for on the PATH of a login shell too, since Finder starts apps
  with a short one.
- On macOS an app that still runs from its download is in a temporary place, so nothing
  that would point at it is offered until it has been moved.
