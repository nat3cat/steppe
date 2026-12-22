# Plug-in hosting

`host/clap-host` loads CLAP and VST3 plug-ins and plays them, in this process or
in one of their own. The engine and the sandbox both use it and see one class,
`host::Instance`: they never ask which format a plug-in has or where it runs.
Why it is built this way is in [ADR-0013](../decisions/0013-plugin-isolation.md)
(processes of their own), [ADR-0017](../decisions/0017-vst3-hosting.md) (VST3) and
[ADR-0081](../decisions/0081-waiting-for-bridged-plugins.md) (waiting for them).

| subject | public header, in `host/clap-host/include/supple/host/` | code, in `host/clap-host/` |
|---|---|---|
| a plug-in | `instance.h`, `process.h` | `src/instance.cpp`; one `Backend` for each kind: `src/clap_backend.h`, `src/vst3_backend.h`, `src/remote_instance.h` |
| finding plug-ins | `scan.h`; `catalogue.h` keeps the list and its report | `src/scan.cpp`, `src/vst3_module.cpp` |
| the bridge, host side | `bridge.h`, `bridge_live.h` | `src/bridge_process.h`, `src/remote_audio.cpp` |
| the bridge, its own side | | `bridge/server.h`, `bridge/hosted_instance.h`, `bridge/audio_thread.h` |
| what they say to each other | | `src/bridge_messages.h`, `src/bridge_memory.h` |

## An instance

Threads follow CLAP. The thread that creates an instance is its main thread:
parameters, state, editors, activation and destruction belong to it. One audio
thread at a time starts, processes, flushes and resets it. A host with several
audio threads takes an instance with `claimOwner()`, one compare-exchange, and
never by asking for the owner first: two threads could both find it free.

- **The lifecycle is enforced, not trusted.** A plug-in that refuses to start is
  not processed. Deactivating while it processes is ignored and logged.
  Destroying it closes its editor, then stops, deactivates and frees it.
- **A restart waits.** When a plug-in asks to be reactivated (CLAP
  `request_restart`, a VST3 latency change) while it processes,
  `restartPending()` says so until processing stops. The next
  `serviceMainThread()` then reactivates it with the frame range it had. One
  that fails is reported by `takeNotifications()`.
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
- The **key** (sidechain) is the first input past the main one. It is active only
  while something feeds it, set before activation, because many compressors
  listen to an active silent key instead of their own input.
- Outputs past the main one go to `auxOutputs`, in order. What the caller gives no
  room for goes to scratch.
- A VST3 may have 128 buses each way with 64 channels each. In a bridge the main
  ports and the key are limited to 16 channels, and 128 auxiliary channels come
  back. Anything larger is refused with `host.layout`.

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
there belong to no block and are dropped.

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
- **The outcome is cached, failures included**, until a file of the module
  changes in size or time. A person who asks for a rescan means the failed ones too
  (`Rescan::Failed`): a slow first start is no reason to stay hidden.
- **Script players are never cached.** What they offer is the scripts in their
  library, about which their file says nothing.
- Without a bridge a scan on the main thread reads the modules in this process
  and warns. One on a worker is refused, because plug-in code must not load
  there.

VST3 modules are never unloaded; CLAP modules go with their last instance.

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
[editor-picture extension](editor-picture-extension.md).

## The bridge

A bridge is the same hosting library in a process that serves one host over a
control channel, with memory shared for each activated instance. One bridge can
serve many instances. If it dies, all of them fail, and nothing else does. It
protects against crashes, not against hostile code.

**A bridged plug-in sounds the same as one in process, bit for bit**, with the
same events kept, dropped and counted
(`host/engine/tests/test_bridge_engine.cpp`, `host/clap-host/tests/test_note_output.cpp`).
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

`host/clap-host/tests/test_clap_host.cpp` holds a bridge back and checks each of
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

## In a session

The engine makes and keeps the instances of a project
(`host/engine/include/supple/engine/instance_pool.h`).

### Where a plug-in runs

An fx says `in_process`, `shared_bridge` (one for all that say so), `dedicated`,
or `inherit`. Inherited, our own plug-ins run in process and others as the app's
preference says. This is settled when the instance is made, so changing the
preference reloads nothing. `fx.describe` says where one runs. Offline renders and
probes make instances of their own, and an inherited one runs in process there.

### Loading one differently for this run

`plugin.override` protects a run from a plug-in, by format and id, whatever the
project says. A person or an agent sets it, never Steppe by itself, usually
because of a [crash report](diagnostics.md#safe-loading). It is forgotten at the
end of the run and never saved: a project saved meanwhile is byte for byte the
one saved without it.

- **`disable`** goes the way of a plug-in that is not installed: an effect passes
  audio on, an instrument is silent, the project keeps the fx, and a render
  equals one without the plug-in. What would load it answers `plugin.disabled`.
- **`bridge`** gives every instance a bridge of its own, before anything the fx
  says. It is refused for our own plug-ins, whose faults are ours to fix, and
  when there is no bridge: falling back to this process is wrong for a safety
  measure.
- Every pool of instances gets a copy of the overrides when it is made, on the
  main thread, so no worker reads the app's. Every probe follows them too. A
  probe is then a process, so fx of one plug-in share one.
- Changing an override replaces the running instances. What they had not saved is
  lost, and held notes end.

### Trying one before adding it

`plugin.describe` in the DAW makes a temporary instance and throws it away. It
follows the overrides, and touches no running instance and no saved state.
`plugin.scan` with `wait: false` scans in a job, one bridge for each module, ours
too, since a worker may not load plug-in code. A second request returns the scan
that is running.

### When one fails

A fault, or output that is not a number, takes out that instance only; others in
the same bridge play on. An effect passes its input on, delayed as before, an
instrument falls silent, and what it held ends. `fx.failed` says why, once. Only
`fx.restart`, or replacing the plug-in, makes it again. An offline render fails
instead. How the audio thread does this is in
[engine](engine.md#plug-ins-in-a-session).

## Tests

`clap-host.tests` hosts the plug-ins in `host/clap-host/tests/fixture_plugins.cpp`
and `fixture_vst3.cpp` beside it, each made for the behaviour a test needs.
`rtsan-bridge-selfcheck` proves that a bridged live call allocates nothing, and
that it would be caught. Real windows are tested only with
`SUPPLE_GUI_DISPLAY_TEST=1` on a desktop.
