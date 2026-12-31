# Plug-in hosting

`host/clap-host` loads CLAP and VST3 plug-ins and plays them, in this process or
in one of their own. The engine and the sandbox both use it and see one class,
`host::Instance`: they never ask which format a plug-in has or where it runs.
Why it is built this way is in [ADR-0013](../decisions/0013-plugin-isolation.md)
(processes of their own), [ADR-0017](../decisions/0017-vst3-hosting.md) (VST3) and
[ADR-0081](../decisions/0081-waiting-for-bridged-plugins.md) (waiting for them).
What the engine does with the plug-ins of a project is in
[plug-ins in a session](session-plugins.md).

| subject | public header, in `host/clap-host/include/supple/host/` | code, in `host/clap-host/` |
|---|---|---|
| a plug-in | `instance.h`, `process.h` | `src/instance.cpp`; one `Backend` for each kind: `src/clap_backend.h`, `src/vst3_backend.h`, `src/remote_instance.h` |
| finding plug-ins | `scan.h`; `catalogue.h` keeps the list and its report | `src/scan.cpp`, `src/vst3_module.cpp` |
| presets of a plug-in's own | `presets.h` | `src/presets.cpp`, `src/clap_presets.cpp`, `src/vst_preset.cpp` |
| the bridge, host side | `bridge.h`, `bridge_live.h` | `src/bridge_process.h`, `src/remote_audio.cpp` |
| the bridge, its own side | | `bridge/server.h`, `bridge/hosted_instance.h`, `bridge/audio_thread.h` |
| what they say to each other | | `src/bridge_messages.h`, `src/bridge_memory.h` |

## An instance

Threads follow CLAP. The thread that creates an instance is its main thread:
parameters, state, editors, activation and destruction belong to it. One audio
thread at a time starts, processes, flushes and resets it. A host with several
audio threads takes an instance with `claimOwner()`, one compare-exchange, and
never by asking for the owner first: two threads could both find it free. The
main thread takes it the same way (`Instance::Hold`) for what a plug-in allows only
while nobody processes it: a state, a restart, another rate or key input. Where an
executor has it already, a new state goes into a fresh instance. So it does for one
that the renderer has let go of and the callback takes next, once what is rendered ahead
has played (`setExpected`): it goes on there with what it has.

- **The lifecycle is enforced, not trusted.** A plug-in that refuses to start is
  not processed. Deactivating while it processes is ignored and logged.
  Destroying it closes its editor, then stops, deactivates and frees it.
- **A restart waits.** When a plug-in asks to be reactivated (CLAP
  `request_restart`, a VST3 latency change) while it processes,
  `restartPending()` says so until processing stops. The next
  `serviceMainThread()` then reactivates it with the frame range it had. One
  that fails is reported by `takeNotifications()`.
- **It hears whether it plays or makes a file** (`setRenderMode()`, before an
  activation): CLAP's render extension, VST3's process mode. A CLAP with a hard
  realtime requirement and a VST3 of the subcategory `OnlyRT` are left at playing.
  [Renders](render.md#the-pass) say when it is used.
- **`tail()` is in frames, and `UINT32_MAX` has no end**, for CLAP's `INT32_MAX` and more as for VST3's
  `kInfiniteTail`. Without the extension it is 0 and `reportsTail()` is false: the
  plug-in has said nothing, and may sound on. VST3 can't tell the two apart.
- **Errors carry the plug-in's own words.** What a plug-in logged is kept, the
  newest 256 lines, and its last lines are the details of an error it caused.
  Lines from the audio thread go through a lock-free ring.
- **Text is read within its buffer**, terminated or not. VST3 text that is no
  valid UTF-16 becomes U+FFFD. Text for a parameter that is no valid UTF-8 is
  refused with `host.param_text` before the plug-in sees it.

### Parameters and state

A VST3 has two values for a parameter: the plain one, which every command and
`ParamInfo` use, and the normalized one its processor takes.
`paramsNormalized()` says which an event must carry. The conversion asks the
plug-in's controller, so it happens on the main thread, before playing. CLAP has
one value.

`setParam()` reaches an active plug-in with the next block or `flushParams()`,
and an inactive one at once. A block's own events go first when both do not fit;
the rest wait for the next block. **Loading state is a barrier:** edits queued
before it never arrive. Saving the state of an inactive plug-in first delivers
what is queued, so the file holds what the user sees. A VST3's state is its
component's, then its separate controller's. A controller that has none is no
error.

`modulationEpoch()` moves whenever a plug-in may have forgotten its modulation
amounts (activation, reset, state, patch), and whoever sends only changes sends
all of them again.

### Ports

An instance settles its ports before it is made, preferring the stereo
configuration with the most outputs. A bridged plug-in shows the ports it would
have in process: when activation changes them (a VST3 may adapt its buses), the
host asks once more for memory of that size.

- A mono main port meets a stereo block: its input is the mean of the two
  channels, its output is copied to both.
- A wider main output (surround) keeps its first two channels as the pair, and the
  others come first in `auxOutputs`. A main input channel the caller gives nothing
  for is silent.
- What there is to connect them to depends on the plug-in's place:

  | in | channels | the first two are |
  | --- | --- | --- |
  | a strip's chain | 2 to 128, set by `track.set channels` | the mix |
  | a take's chain | those of the take's file | what the track plays |
  | an input chain | those of the hardware input; all are recorded | what is monitored |
  | a rack | [two and 16 more](rack.md#plug-ins) | the module's L and R |

  [Pins](../decisions/0020-auxiliary-channels.md) connect them, in a rack cables. A stereo file or input, a MIDI take
  and a rack recorded as an input have a pair and nothing more to give.
- A plug-in may have no main output (a meter, a sender) or no audio at all. It is
  called like any other, and the audio is the caller's to pass on.
- The **key** (sidechain) is the first input past the main one. It is active only
  while something feeds it, set before activation, because many compressors
  listen to an active silent key instead of their own input. Pins and routes reach
  every channel of one wider than a pair, in a rack cables do, and a mono one hears
  the mean of the two.
- Outputs past the main one follow in `auxOutputs`, in order. What the caller gives no
  room for goes to scratch.
- A VST3 may have 128 buses each way. Main ports and the key may have 64 channels, and
  anything larger is refused with `host.layout`. From a bridge 128 auxiliary channels
  come back.

### Notes and events

A block takes up to 2048 events, sorted by time. The rest are dropped and
counted. Every note has an id, and an end or a choke reaches the voice by it.

| event | CLAP | VST3 |
|---|---|---|
| note | note event, or MIDI when the port takes only that (a choke is then a note off) | note event; the host remembers it and ends it on a wildcard, a choke or a reset |
| parameter | value event | point in the normalized domain |
| `ParamMod` | modulation, for one voice when it names a note id | ignored |
| `NoteExpression` | note expression | ignored |
| `Midi` | MIDI | a note, or the parameter the plug-in maps that controller, pressure or bend to; the rest is ignored |

What comes out goes to a sink the caller owns, sorted by time without moving
events of the same time. The audio thread never makes room: what does not fit is
`dropped`. Notes stay notes, and MIDI is one MIDI 1.0 short message. MIDI 2.0
and per-note pressure are converted when MIDI 1.0 can say it, else counted as
`unsupported`, like SysEx and malformed events
(`host/clap-host/tests/test_note_output.cpp`).

A CLAP that puts out parameter changes while nothing plays has them collected in
`takeIdleOutputs()`: the oldest 1024 are kept, and the loss is counted. Notes
there belong to no block and are dropped. A plug-in that takes its editor's
changes over only while it processes says nothing then: `settleEdits()` gives one
that nobody plays a few short blocks of silence on the main thread, and what it
puts out is collected with the rest.

A **VST3 editor's** edits are queued to its processor and come back with the
next block as a gesture, as a CLAP's do. They are recorded and hold a writing
automation lane, and are never mistaken for the plug-in echoing the host. A drag
longer than one block holds continues in the next. A drag whose end can no longer
come (a state load, a deactivation, an editor closed under the pointer) is ended
in its place in the queue.

### A block's outcome

`processBlock()` answers `Ok`, `Skipped` (the plug-in was not called), `Late` (a
bridge did not answer in time) or `Fault` (it reported an error). It never
quarantines: the caller decides, and `quarantine()` takes the instance out for
good. From then on nothing calls it on the audio thread, and only a new instance
brings the plug-in back.

### Asking for the main thread

`setMainThreadWake()` gives an instance the relay it rings when it needs its main
thread: a callback, a restart, a flush, changed state, an editor's request, a
log line. What is wanted is published before the bell rings, and the main thread
clears the bell before it looks, so nothing asked meanwhile is lost. Ringing
allocates and blocks nothing. The relay outlives the instance. Timers and
descriptors a plug-in registered count whether its editor is open or not:
`nextTimerMs()` and `watchedFds()` are part of the app loop's wait.

## Finding plug-ins

`scan()` reads files and folders for `.clap` modules and `.vst3` bundles, in the
order given; `defaultSearchPath()` is `CLAP_PATH` and `VST3_PATH`, then the
standard folders of the platform. It never looks inside a bundle for more. With
one id in several places the first wins, and the others are `shadowed`.

- **Every module that is not ours is opened in a bridge** (`<slug>-bridge
  --scan`), which has 20 s and 1 MiB for its answer. A plug-in that crashes or
  hangs there is an entry in the report, not in the app. Up to four are read at
  once; the list and the report keep the order of the search path.
- **A scan in the background ends when it is cancelled** (`job.cancel`, another
  project, quitting), also while a plug-in hangs. What it had read stays in the
  cache, and what it cut off has not failed.
- **The outcome is cached, failures included**, until a file of the module
  changes in size or time. A person who asks for a rescan means the failed ones too
  (`Rescan::Failed`): a slow first start is no reason to stay hidden.
- **Script players are never cached.** What they offer is the scripts in their
  library, about which their file says nothing.
- Without a bridge a scan on the main thread reads the modules in this process
  and warns. One on a worker is refused, because plug-in code must not load
  there.

VST3 modules are never unloaded; CLAP modules go with their last instance.

## Presets

What a plug-in brings besides the [presets a user saves here](session-plugins.md#patches-and-presets):

| kind | found by | loaded by |
|---|---|---|
| `.vstpreset` file | `findPresets()`: below `<folder>/<vendor>/<plug-in>` in the preset folders of the VST3 documentation, when the class id in the file's header is the plug-in's | setting the component's and the controller's state |
| program of a VST3 | `Instance::programs()`: the program lists of its units that have a parameter to select one | that parameter |
| preset of a CLAP | `findPresets()`: its preset-discovery factory, in a bridge of its own (`<slug>-bridge --presets`) | `clap.preset-load` |

- **A search runs plug-in code, so it never runs in this process.** It has 20 s and 32 MiB for its answer, and
  what it found by then is a list that says it is `truncated`. A crash or a hang is the list's `problem`.
- The host walks the folders a CLAP names, not the plug-in, up to 50,000 files and 16 folders deep. A list
  holds 20,000 presets.
- `Instance::loadPreset()` may only take note of the preset: some plug-ins load it when their main thread is
  served, others while they process. `serviceMainThread()` and `settleEdits()` before `saveState()` are for them.
- A `.vstpreset` file that holds one program and no state is refused, and says so.
- The programs a VST3 lists are those of its bank, which is part of its state. A program is therefore chosen on an
  instance with the settings the effect has (`FxQueries::twin()`), and only what the program changes is new. Every
  other preset is all of the settings, and loads on an instance that has none.

## Editors

`openEditor()` takes a native parent: an X11 window, an `NSView` or an `HWND`.
Sizes are pixels on Linux and Windows and points on macOS, where the view follows
the backing scale by itself and is never told a factor.

`setEditorScale()` is for a window that moved to a display of another scale. A
resizable editor that did not resize itself keeps its logical size. The answer
is the size to give the window.

**In a bridge** an editor embeds across processes on Linux and Windows. macOS
does not allow that, so the bridge owns a window with the editor in it and keeps
it just above the app's window, without taking the focus. The app gives the
number of that window, never a pointer. It learns where the user put the
bridge's window from `EditorRequests::frame`, and from `takeClosedEditorFrame()`
at the end, in points from the top left of the primary display. Other
applications can cover such a window.

`drawEditor()` pictures an editor without a window, for plug-ins with the
[editor-picture extension](editor-picture-extension.md). `EditorRequests::keys` are
the keys an editor had no use for: what a plug-in with the
[editor-keys extension](editor-keys-extension.md) hands over, and what comes to a
bridge's own window on macOS because no view of the plug-in's has taken it.

## The bridge

A bridge is the same hosting library in a process that serves one host over a
control channel, with memory shared for each activated instance. One bridge can
serve many instances. If it dies, all of them fail, and nothing else does. It
protects against crashes, not against hostile code.

**A bridged plug-in sounds the same as one in process, bit for bit**, with the
same events kept, dropped and counted
(`host/engine/tests/plugins/test_bridge_engine.cpp`, `host/clap-host/tests/test_note_output.cpp`).
The bridge's audio thread sets the same floating-point mode around a block as the
engine does.

| | Linux | macOS | Windows |
|---|---|---|---|
| control | socket pair | socket pair | duplex named pipe |
| memory | sealed `memfd` | unlinked `shm_open` | pagefile mapping |
| audio wake | shared futex | wait on a shared address | an event each way |
| "something is new" | `eventfd` | pipe | event |
| its death | `pidfd` | `kqueue` | process handle |

On macOS `waitid` also reports a child that was merely stopped, and a stopped
bridge is alive. Read a record with `childEnded()`.

### Messages

Each request is a struct in `src/bridge_messages.h` that names its reply;
`fields()` lists what travels, and `acceptable()` says what may. Both sides read
everything they get as untrusted: a wrong size, count, enum or descriptor is an
error, never a crash.

- `kVersion` is one number for every platform. **Raise it with any change** to a
  message, to the shared memory or to their meaning. A bridge runs only with the
  host it was built with; `Subscribe`, the first request, never changes and finds
  out.
- Descriptors come only with `Activate`, `Subscribe` and `KeepRun`. The bridge
  closes one it does not keep before it answers.
- The bridge refuses a bad request and goes on. A bad *reply* ends the bridge: the
  stream can no longer be trusted. The host never touches a handle a reply names.
- A message may be 1 GiB, for plug-ins that keep their samples in their state. It
  is carried in parts of 16 MiB. A larger one is not sent: the request fails with
  `bridge.message_size`, and the bridge and everything in it goes on.

### Hearing from it

The host does not poll. The bridge collects what is new for each instance, rings
once and stays silent until the host acknowledges. The answer to `Acknowledge`
names the instances with news, and the host then asks those, in that order, each
once. News during that rings again. A request that changes what the host would
be told marks its own instance, so the host looks without being rung.

After the bridge dies, or when a request failed, every instance is asked, and
each finds out. What was collected is bounded: 4096 parameter clears (more is an
error) and 1024 idle outputs. Both sides count what they lost.

An idle bridge sleeps: its main thread waits for the channel, its plug-ins'
timers and its window system, and its audio threads wait without a timeout.

### Waiting for it

Off the device callback a call has a deadline, and a bridge that misses it is
killed with every instance in it.

| call | deadline |
|---|---|
| a block | 2 s, or the instance's own (`setCallDeadlineMs()`; an offline render sets 60 s) |
| start, stop, reset, flush | 5/2 of that, plus 2 s |
| making an instance | 20 s |
| any other request | 10 s, or longer when the instance's own deadline is |

The deadline is for each part of a message, and a plug-in given a large state has
a second more for each part of it.

`abandonBridge()` ends such a wait from any thread within 10 ms, for a render
nobody wants any more. It takes every instance in that bridge along, so only the
owner of all of them may call it.

Under a **live deadline** (`LiveBridgeDeadline`, set by the callback for each
cycle) a call spins briefly, then waits until the deadline and does nothing else:
it does not look whether the process lives, and never kills it. Unanswered, the
block is `Late`: silent, with `OutputEvents::lost` set. The request stays
outstanding, and nothing touches the shared memory before its answer. After 50 ms
of late blocks the instance has failed, and the main thread ends the process.
On Windows the wait ends on a high-resolution timer, or by spinning where there
is none, since an ordinary wait can be 15.6 ms late.

A start that is not answered in time is not a refusal: `startUnanswered()` says
so, asking again takes the answer, and it fails only after the deadline of a
start, counted from when it was asked.

### What a late plug-in is told afterwards

**No note off, pedal or parameter change is lost.** The events of skipped blocks
are carried to the next one, at its first sample and before its own, up to 512
(`RemoteInstance::kMaxCarried`):

- Of each parameter, amount or expression only the newest is carried, unless a
  note it may address begins or ends in between.
- A note on and the amounts and expressions right after it, a *strike*, stay
  together.
- When there is no room, values of single voices go first. If the notes still do
  not fit, all of them are dropped and the plug-in is reset before its next
  block, so no note hangs. Global parameters keep their newest value.
- A block's own events are never displaced by what was carried.
- A stop, a reset and a flush asked for meanwhile are kept, once each, and sent
  first, in that order. A reset forgets the notes carried before it.

`host/clap-host/tests/test_bridge_late.cpp` holds a bridge back and checks each of
these.

### The scheduling of its audio thread

Each command says which class to run it in: the engine's background class, or the
callback's while a live deadline holds. A thread that waits is then never behind a
less important one. On macOS the class is sized by the device's period, given as
a duration, because an oversampled plug-in runs at another rate. A refusal is not
an error; `bridgeThreadRefused()` reports it. `bridgeTiming()` says where the
time of bridged calls went.

### Its death

A bridge belongs to the host's process group or job, so it never outlives the
app. How it ended is observed on the main thread. If it died of a crash,
`bridgeIncident()` names the [report](diagnostics.md#plug-in-bridges) it left. A
bridge the host killed leaves none.

## Tests

`clap-host.tests` hosts the plug-ins in `host/clap-host/tests/fixture_plugins.cpp`
and `fixture_vst3.cpp` beside it, each made for the behaviour a test needs.
`rtsan-bridge-selfcheck` proves that a bridged live call allocates nothing, and
that it would be caught. Real windows are tested only with
`SUPPLE_GUI_DISPLAY_TEST=1` on a desktop.
