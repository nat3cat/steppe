# Crash reports

What a program records about itself while it runs, what becomes of it when the program ends badly, and
what a plug-in named in a report means for the next start. Why it works this way is in
[ADR-0083](../decisions/0083-crash-reports.md); what the app shows is in
[the dialogs' spec](gui-dialogs.md#crash-reports).

| Part | Where |
| --- | --- |
| the execution table, the plug-ins, the last commands, the crash record and the fault handlers | `libs/diagnostics-context` |
| the run's file, reports, the reader, suspects, the restart notice | `host/diagnostics` |
| whether a suspicion applies to the plug-in installed now | `host/engine/src/app/suspects.h` |
| build ids of files on disk | `libs/image-identity` |
| the names of the functions in a report | `tools/crash-symbols/resolve.py` |

All of it is GPL and for the DAW only: `cmake/LicenseIsolation.cmake` and `tools/license-check` keep it out
of plug-ins, modules and the MIT libraries.

## A run and its file

`diagnostics::runFrontend` wraps the `main` of the app and of the headless engine. It makes one private
file, `<incident>.run`, in the user's `<local data>/<product>/diagnostics` folder and keeps it open for as
long as the process lives. The file is a `RunRecord` byte for byte
(`libs/diagnostics-context/include/supple/diagctx/record.h`):

- the header, when the run starts: the incident's id, the build, the platform and the role;
- a plug-in's entry, when it is made, changes state or goes, together with the build id of its binary;
- the crash, written by the fault handler with one system call.

The rules that everything else relies on:

- **A run is alive while a process has its file open.** POSIX holds a lock with the descriptor; Windows
  refuses others the right to delete it. Both end with the process, however it ends.
- **An orderly end removes the file.** That is a return from `main`, and also Ctrl-C, a terminate request or
  a closed terminal that the program does not handle itself. So a file that nobody holds is a run that
  ended badly: it crashed, was killed, or the machine went down.
- **The next reader makes the report.** Whoever opens the folder afterwards (the next start, a command, the
  viewer) turns each such file into `<incident>.json` and removes it. Nothing formats a report in a
  process that has failed.
- **A program that cannot use the folder runs all the same**, says so once on standard error and leaves no
  report.

The file holds integers, bounded text and build ids. It has no address, path, thread id, memory or
register, and neither has a report. A frame is a build id and an offset in that image. The strings a plug-in
gives of itself are cut to 64 bytes when they are written and made printable when the report is made.

A record of another build is read as far as its header, whose layout never changes, so an update between the
crash and the next start still gives a report that says when and which build. The `.run` markers of builds
that had a supervising process are read the same way.

## The fault handler

`installCrashHandlers` runs before any plug-in is loaded. It handles `SIGSEGV`, `SIGBUS`, `SIGILL`,
`SIGFPE` and `SIGABRT`, the unhandled-exception filter on Windows, and `std::terminate` everywhere. A signal
that somebody else has already is left alone, and what was there before is called afterwards. The process
then dies as it would have, with the system's own core dump or error report.

- **It is async-signal-safe and bounded.** It uses static storage, atomic loads, arithmetic and system calls,
  and every loop has a constant limit. It reads its own stack through the system, which refuses an address
  that a plain read would fault on. It runs on an alternate stack on every registered thread, so a stack
  overflow is described too.
- **One crash is recorded, the first.** A second thread that fails meanwhile waits for the first one to
  finish, for a second at most, before it lets the process die.
- **A record that was not written whole does not count.** It begins and ends with a magic number; without
  both, the report says that the run ended without describing it.
- **Only the failing thread's stack is walked:** by frame pointers on Linux and macOS, which is why
  first-party code keeps them ([building](../guides/building.md)), and by the system's unwinder on
  Windows. The other threads are listed with what they were doing.
- **A sanitizer build installs nothing.** The sanitizer's own report is better.

`libs/diagnostics-context/tests/test_crash.cpp` covers the parts;
`host/diagnostics/tests/lifecycle.py` ends a real program in every way on every platform and checks what the
next start reads.

## What the process was doing

**Threads.** An owned thread registers its role once, while cold, and gives the slot back when it exits. A
thread that is not registered (the driver's audio callback, a plug-in's own) is reported as `other`.

**Plug-in entries.** Every instance and every loaded plug-in library owns a cell of the execution table.
`host::Instance` marks the cell for as long as a thread is inside an entry of the plug-in, with the address
of the marking function's frame. On the audio path that costs two stores. An entry belongs to the thread
whose stack holds its address, and the lowest address is the innermost entry. The address must be taken in
the function that declares the scope, because a constructor has a frame of its own that is gone when it
returns.

**Commands.** The command dispatcher notes the last 64 commands that the model thread began: name, origin and
whether each had ended. Arguments, results and unregistered names are never noted.

## Plug-in bridges

A bridge is a process whose job is to fail without taking the app with it, so its crash is a report of its
own. The host makes the bridge's run file and hands it over when the bridge starts (`KeepRun`); the bridge
describes its plug-ins and its crash there. How the process ended is for the host to say:

- A bridge that dies of a signal or an exception leaves a report with the kind `bridge_exit`.
  `Instance::bridgeIncident` and `engine.status` name it.
- A bridge that is shut down, or that the host kills because it hangs, leaves nothing. The host waits two
  seconds before it kills a bridge that missed its deadline, so one that is just describing a crash can
  finish.
- A bridge that dies like an earlier one of the same run, with the same plug-ins and the same status, leaves
  no report: it would say the same. A run leaves at most three reports of bridges.

A bridge's report is never a restart notice, and never one of the reports that make a plug-in a suspect. Such
a report is the plug-in process's own account, which the plug-in could have written to, so it is shown as a
clue.

## Reports

Schema `supple.crash-report/1.0`; `host/diagnostics/src/report.cpp` writes it. `kind` is `crash`,
`unexpected_exit` (nothing described the end) or `bridge_exit`. A reader takes a kind or a level that it does
not know as `other` and never hides or deletes the report.

`attribution` says which plug-in the evidence points at, and how strongly. The first that holds is taken:

| `confidence` | Evidence |
| --- | --- |
| `fault_in_image` | the failing instruction is in the plug-in's binary |
| `active_token` | the failing thread was inside an entry of the plug-in |
| `concurrent_activity` | another thread was inside one: activity, not blame |
| `recent_command` | no plug-in, but commands had run |
| `bridge_exit` | a bridge died, and this was the only plug-in in it |
| `unknown` | nothing |

`unavailable` states in words what the report does not hold; `dropped` counts what did not fit.

A report is never rewritten. Two small files beside it carry what the user decided, and go with it:
`<incident>.ack`, the user has seen it, and `<incident>.settled`, its suspicion is resolved. The folder keeps
the newest 20 reports, 5 bridge reports and 20 runs of which no report could be made, 50 MiB at most. Only
files that are the user's own, not links, and valid are read, counted or removed.

`supple/diagnostics/reports.h` is the reader for the GUI and for the `crash.*` commands. The folder is
`AppOptions::diagnosticsDir`; with `--workdir` it is inside the work folder, so that a test never reads the
user's own reports.

**The restart notice** covers the unacknowledged incidents of one role: the app announces the app's, a headless
service (never a one-shot `exec`) those of the engine, on standard error. Neither dismisses the other's.

## Suspects and settling

The newest three reports of the application, acknowledged or not, make suspects of the plug-ins they name
with `fault_in_image` or `active_token`. Having seen a report is not the same as having resolved it. A settled
report yields no suspect but keeps its place among the three, so that an older one does not slide back in.

A suspicion applies to the installed plug-in with the same format and id when

- its file has the build id of the report. Another build is not asked about: it may be the fix.
- the report has no build id, and the version is the same.
- the file cannot be read, or the budget for reading files (three files, 250 ms) is used up. Then it is asked
  about.

`Safe loading` below is what is done with it. Suspicion ends when the user chooses to load the plug-in
normally, when an agent calls `crash.settle`, or when a run loaded that build normally, in its own process,
activated it and ended well (`EngineApp::settleCleanSuspects`). A run settles only reports that are older
than its first use of the plug-in, because the app and a headless engine share the folder.

## Safe loading

The engine answers, and never asks or changes how something loads by itself:

- `project.plugins` reads a project, a template or an autosave with the parser that opening uses, loads
  nothing, and says for each plug-in whether a suspicion applies. Its `hash` makes sure that what is opened
  then is what was read (`project.open {expect_hash}`; `autosave_file` for `project.recover`).
- `project.open` and `project.recover` add the warning `project.suspect_plugin` for each suspect that loads
  normally, and load it.
- `plugin.override` chooses for this run: normally, in a bridge, or not at all
  ([load overrides](engine.md)).

The app asks before it opens a project from its window, and remembers a choice for that exact build in its
preferences ([how](gui-dialogs.md#before-a-project-loads)). A project named on its command line it opens
without asking. A stock plug-in is our own fault: it can be left out or loaded, not moved to a bridge.

## Reading a report's stack

    tools/crash-symbols/resolve.py --symbols <folder with the build's binaries> <report>.json

names the functions, with the help of `llvm-symbolizer`. A module is matched by its build id, so it needs the
files of the build that crashed.
