# The command bus

Everything that changes or reads a project is a command, and the interface, agents, scripts and the command line all
call the same ones ([why](../decisions/0007-command-bus-and-control-protocol.md)).

| code | what it does |
|---|---|
| `libs/command-bus` (`supple::cmd`) | the registry, running a command, batches, jobs, the generated references |
| `libs/control-protocol` (`supple::rpc`) | commands over a local socket, and the model thread's event loop |
| `mcp` (`supple::mcp`) | commands as tools for language models, in the process or as a proxy to the socket |
| `libs/lua-bus` (`supple::lua`) | commands from Lua scripts |

**All commands run on the model thread.** Transports read and write on threads of their own and post each request to
it. Other threads may use only `JobManager`, `Dispatcher::post` and the model loop.

## Commands

A command has a name, a version, typed arguments and a typed result, declared once in C++ (`Command<Args, Res>` in
`libs/command-bus/include/supple/cmd/bus.h`). Everything else is made from that declaration: checking, the reference
in `skill/generated/`, the MCP tools, the Lua functions, and one test for each example.

- **Names** are lowercase words with hyphens, joined by dots: `fx.param.set`. There are no underscores, so that an MCP
  tool name (`fx_param_set`) can be turned back. The part before the first dot is the command's *group*.
- **A released name keeps its meaning.** An incompatible change is a new version, which callers choose with `name@2`.
  Without a version they get the newest.
- **The kind** says what a call can do:

  | kind | may | undo |
  |---|---|---|
  | query | read | |
  | edit | change the project, through the host's transaction | one step |
  | action | do things outside the project: play, render, open a device, save | none |

- **The exposure** says who sees it. `McpTool` commands are tools of their own in MCP. `McpExec` commands are found
  with `describe` and called with `exec`. `Internal` ones can be called but are left out of the reference, the tools
  and the counts.
- A summary has at most 80 characters. Every command that is not internal has an example, and `runExamples` runs all
  of them against the fixtures of each application.

### Writing a command

- `set` and `merge` commands can be repeated without harm; `add` returns the new object's id.
- A number with a unit declares it and then accepts text such as `"-6 dB"`.
- Return ids and what the caller needs next, not whole objects.
- The description says when to use the command, what it does not do, and which one to use instead. It is the only
  documentation an agent reads, so surprises belong there.
- An error has a code with one spelling per kind (`track.unknown`), the path of the argument at fault, and a hint that
  says what to do. The hint for a missing object lists the ones that exist, or names the command that adds one.
- **What the caller leaves open is settled in `resolve`**, before `run`: a random seed, the zero crossing where
  `item.split` cuts. The log and the history hold the arguments as `resolve` leaves them, so that a replay does the
  same thing again. If a handler runs another command through `CommandInfo::invoke`, that one's settled arguments
  don't replace the caller's.

### The registry

A registry never changes what it has published, so a copy shares all of it and costs little: the interface copies the
engine's registry and adds its own commands. Each application gives every group one line of at most 70 characters
(`describeGroup`). Its tests fail for a group without a line and for a line without a group.

## Running a command

`Dispatcher::execute` is the only way in. In this order:

1. **Admission.** Checks installed with `guarded` can refuse the call, also inside a batch or a script.
2. **Lookup.** An unknown name gives `command.unknown` with up to three close ones, an unknown version
   `command.version`.
3. **Arguments** are checked against the schema once, before any transaction. `command.invalid_args` lists every
   problem in `details`, and repeats the first correction in its own hint for clients that show only that.
4. **Transaction.** An edit opens one, unless one is open already.
5. **The handler** runs: `resolve`, then `run`. It may name the member at fault as `/track`; the caller sees
   `/args/track`. A path that does not start with a slash is a place in a text and stays as it is.
6. **The result** is checked against its schema. `command.bad_result` is a fault in the command, and an edit is taken
   back.
7. **After it:** the transaction is committed, warnings are added to the reply, the call is logged, and posted work
   and the events of jobs go out.

Every call is logged, failed ones and the steps of a batch too: who, what, with which arguments, how long, and the
first 200 bytes of the result. A crash report holds the names of the last commands, never their arguments
([diagnostics](diagnostics.md)).

### Transactions

- One transaction is one undo step. If anything in it fails, all of it is rolled back. Commands called while it is
  open join it.
- **An action can't run in a transaction** (`batch.not_transactional`), because it could not be taken back. A host may
  except single actions through `actionTransactional`.
- A script can catch the error of one command and go on. Therefore the host makes a savepoint before each command in
  an open transaction and restores it when that command fails. If it can't be restored, the whole transaction fails
  with `transaction.restore_failed`, whatever the script catches.

### Batches

`batch` runs up to 256 steps in one transaction.

- The names, the kinds and the form of all steps are checked before the first one runs.
- The first step that fails ends the batch with `batch.step_failed` at `/steps/<i>`. Its own error is in `details`.
- A step named with `as` can be used later: a string that is exactly `"${name.member.0}"` becomes that value of its
  result. `batch.bad_reference` lists the names there are. There are no expressions.
- Batches don't nest.

### Warnings

A command that did its work can still have something to say. A successful reply then has `warnings`, a list of
`{code, message, path}`. Where a code has several causes, `reason` is a fixed word for this one; a client compares
that and never the message.

- The command's own warnings come first and those of the bus after them, without repeating one.
- A result that is not an object becomes `{result, warnings}`.
- In a batch they stay with the step.
- The result is checked before they are added, so warnings can't hide a bad one.

## Jobs

Work that takes long runs on a thread of the host. The command returns a job at once; `job.get` shows its progress,
and the events `job.progress` (at most twice a second) and `job.done` go to subscribers.

- **An agent's long command doesn't hold the window up.** A caller that can wait without the model thread says so
  (`Dispatcher::execute` with an `Answer`), and the handler then gives its work to a job and returns
  `Context::answerLater`. The caller gets the job's result or error as if the command had done the work itself. Every
  command with long work does this: renders, analyses, listening, freezing, exports, captures and collecting. For all
  other callers (the window's own code, scripts, the command line, a step of a batch) it works on the calling thread.
- After 20 seconds such a caller is answered with the job's status and the warning `job.running` instead: the work goes
  on, and `job.wait` and `job.get` then have the rest, with the audio it asked for. So no client loses a long render to
  its own time limit.
- `job.wait` waits for at most 30 seconds. A longer wish is cut to that, and the reply says so.
- **Cancelling takes effect at once for the caller**: the job is `cancelled`, and its thread stops when it next looks
  at its flag. A job that fails or is cancelled may still have a `result`, such as the files it wrote until then.
- The last 100 finished jobs are kept. A `Transient` job belongs to one part of the program instead: it has no events,
  is not in the list, and lives until its owner releases it.
- **A thread that needs the model thread uses `Dispatcher::post`.** The work runs after the next command, or when the
  host's loop wakes, and also while `job.wait` waits. Work that changes the project is posted as `PostKind::Edit`; it
  waits until no transaction is open, so that it can't become part of a stranger's undo step.
- The dispatcher's destructor stops the host's workers first (`Host::stopJobs`), then the jobs go.

## Finding a command

An agent reads in three steps, each with a budget in bytes of compact JSON. When one is full, split the group or
shorten the text; never raise the budget (`engine.cli-numbers`, in `host/engine/tests/test_cli.py`, holds them for the
real registry).

| MCP | command line | answer | budget |
|---|---|---|---:|
| `describe {}` | `registry --groups` | all groups, one line each, at most 60 | 5,000 |
| `describe {group}` | `registry --group NAME` | the group's commands with their summaries | 4,000 |
| `describe {command}` | | everything about one command | 16,000 |
| `describe {text, kind, tag}` | | commands from all groups, at most 60 | 6,000 |

- **Nothing is cut silently.** A search with more than 60 results says `truncated` and how to narrow it.
- **An empty answer says why.** It repeats the filters and names other groups whose line has the word. A group, kind
  or tag that doesn't exist is an error that lists the valid ones.
- A command over its budget keeps its arguments whole and shows a shorter view of the result
  (`result_view: "compact"`), with a hint where the full schema is. That is only what `describe` shows:
  `registry.describe`, the export and the checks use the full one. So a large result needs no shorter descriptions,
  but large arguments do.

`registry` alone prints the whole registry as JSON. `registry --markdown-dir` writes the reference in
`skill/generated/`, one file per group, and moves results over 8,000 bytes to `<group>.results.md`. Tests compare the
references with the registry, so run `tools/gen/update-generated.sh` after a change.

## The control socket

A running application listens on `<runtime folder>/<slug>/<instance>.sock`. The protocol is JSON-RPC 2.0 with one JSON
value per line, and a method is a command name.

- **`rpc.hello` comes first**, with a client name and protocol 1. The name is what the log and the history show.
- `rpc.subscribe {topics, filter}` sends events until `rpc.unsubscribe`. Each has a number per topic, so that a gap
  can be seen.
- Requests of one connection are answered in order. Those behind one that a job works for wait until it is answered;
  other connections and the window don't. Arrays of requests are refused in favour of `batch`, and requests
  without an `id` are ignored.
- `data` of an error is the command's error with its code, path, hint and details.

| situation | JSON-RPC code |
|---|---|
| not JSON | -32700 |
| not a request, an `id` over 1,024 bytes, a frame that is too large | -32600 |
| no such command or version | -32601 |
| arguments don't fit | -32602 |
| any other error of a command | -32000 |

### Who may connect

The socket can be opened by its user only. The runtime folder must be a real folder that the user owns, not a link;
otherwise the server refuses to start (`rpc.path`). Where it is on each system is decided by `paths::runtime` in
core-base.

**The server holds a lock on `<socket>.lock` as long as it lives.** The lock says who owns the address. Trying to
connect does not: macOS refuses a connection to a busy server as it does for a dead one. A socket file without a
holder is left over from a crash and is replaced. When it stops, a server removes only the files it made itself, the
lock last and while it still holds it. A server that had opened that one just before gets a lock on a file without a
name, notices, and tries again with the one that has it (`EndpointLock`).

### Limits

They keep one client from stopping the application or the other clients.

| what | limit | beyond it |
|---|---:|---|
| one message, either way | 16 MiB | `rpc.message_size` and the connection closes; `rpc.response_too_large` |
| JSON values in a message | 1,000,000 | `json.parse.too_many_values` |
| connections | 64 | closed at once |
| subscriptions of a connection | 64 | `rpc.subscriptions` |
| waiting requests of a connection | 16, or 32 MiB | the server stops reading from it |
| unsent replies of a connection | 32 MiB | `rpc.response_too_large`, and it stops reading |
| waiting events of a connection | 256, or 1 MiB | dropped; `event.dropped` says how many |
| waiting requests of all connections | 1,024, or 64 MiB | `rpc.busy` |

### The client

`rpc::Client` waits for each answer, 30 seconds unless told otherwise, so it must not run on the model thread it talks
to.

- Any failure of the transport closes the connection, so that a late answer can never be taken for the next one. The
  next call connects again and repeats `rpc.hello`.
- **A request that failed is never sent again by itself.** After a timeout it may have run. `callWithDelivery` says
  `Unsent` only if no complete request can have left.

## MCP

`<slug>-engine --mcp` and `<slug>-sandbox --mcp` are MCP servers on their standard input and output. `<slug>-mcp` is
one for a running application, over its socket. Versions 2025-06-18 and 2025-11-25 of the protocol are supported.

### Tools

- A tool has its command's name with underscores and always calls the newest version. Beside them are `describe`,
  `exec` for any command or a batch, and in the DAW `query` for any query, which clients may allow without asking.
- **By default only the `McpTool` commands are listed**, about fifty for the DAW. The complete list must stay below
  60,000 bytes, because many clients put it into the model's context. `--tools all` lists every command.
- A tool's description begins with the summary, since some clients index the first sentence only. After it comes the
  short `mcpHint` if there is one, else the description. Units are written into the text, because clients ignore
  keywords they don't know. Tools have no output schema; `describe` shows it.
- The first 512 characters of `instructions` say what the program is and how to find commands.

### Calls

A result comes as text and, if it is an object, as `structuredContent`. An error of a command is a result with
`isError`; a tool that doesn't exist is an error of the protocol. The client's name from `initialize` goes into the
log and the history, and each `initialize` replaces it.

**Sound.** A render that was asked for `include_audio` names its files in `inline_audio`, and the MCP server reads
them and adds them as audio. The commands' results never hold the sound itself, so they stay small for everyone else
and nothing large crosses the socket. Only the render and preview commands listed in `mcp/src/server.cpp` can do this,
and a wait for the job of one, so that no other result can make the server read a file. One result names at most 8 files and 16 MiB; the rest are
listed in `inline_audio_omitted`.

### The proxy

- **It starts whether the application runs or not**, because clients report a server that doesn't start as broken. The
  build puts the engine's tool lists into the program (`mcp/tools/embed_tools.cmake`), and it shows those until it has
  reached the application. It never shows fewer: many clients read the list once and ignore later changes.
- A call while the application is closed fails with `mcp.app_not_running`. The hint has the command that opens it. The
  proxy never opens it itself.
- From the application it reads the list of commands once and the description of each tool it shows. Everything else it
  asks for when it is needed. Starting and listing wait 5 seconds for it at most.
- After the application starts or restarts, the next call finds the new connection and reads the list again before it
  decides anything. If the client was shown another list, as from another version, it gets
  `notifications/tools/list_changed` before the answer.
- **A call is repeated once, and only if it was certainly not sent.** It then goes through the new list from the
  start. An edit whose answer was lost is not repeated (`mcp/tests/test_mcp.cpp`).
- Calls to an application of a version without `exposure` in its list are refused with a hint to update both, not
  served from guesses.
- It waits 60 seconds for an answer, twice what `job.wait` may take.

### Standard input and output

**A client that doesn't read its output stops its own requests, not the program.** Output has a thread of its own and
at most 64 MiB. While that is not written, no more input is read, but the program's timers, devices and events go on.
They also run while a request arrives in pieces, at least every 4 KiB. When the input ends, all answers are written
before the program ends. An answer that is too large becomes `mcp.response_too_large`.

On Windows, a program that reads from a console rather than a pipe may wait for a key before it ends.

## Scripts

`script.run` runs Lua 5.4 on the model thread ([why Lua](../decisions/0006-embedded-scripting.md)). The functions come
from the registry: `q.track.add{name = "Bass"}` calls `track.add` with the same checks, history and errors as everyone
else. `q.batch(label, function)` is one transaction, `q.run(name, args)` calls a command by its name,
`q.on(topic, function)` subscribes to events.

- **A script reaches nothing but commands.** It has the string, table, math, utf8 and coroutine libraries. `load`
  takes text only. Finalizers are refused, since they run where the limits can't see them.
- **A limit that is reached stays reached** until the outermost call returns, also if the script catches the error.
  Time spent inside commands doesn't count. Memory has a hard limit.
- A script keeps its variables and subscriptions under its name until the project is closed. Its commands appear as
  `lua:<name>` in the history.
- An event reaches the scripts after the command that sent it has finished. A handler may run commands; when handlers
  answer each other more than 8 deep, the rest is dropped.
- Errors are tables with `code`, `message`, `path`, `hint` and `details`. One that is caught and raised again is
  unchanged.
- A table becomes a list or an object as the schema says; without a schema, an empty one is an object.
- What a script prints is kept up to 1,000 lines and 1 MiB. The oldest lines go first, and `log_dropped` counts them.

## The model thread's loop

`rpc::ModelLoop` runs posted work, timers and watched sources of a program without a window. The interface runs the
same loop inside its own (`setWaker`, `waitable`, `pump`).

- It sleeps until something happens. There is no polling, and a wait never ends before its time.
- **Cancel on the model thread before you free what a callback uses.** There it takes effect at once, even for a
  callback that is already due. From another thread, one call may still be running.
- A signal wakes the loop only through `waitable()`, because the waker must not be called in a signal handler. A
  program that embeds the loop has to watch it.

## Tests beyond the libraries' own

`tests/integration` drives the real programs over MCP, up to a whole song in `mcp_journey.py`.
`engine-command-inputs.tests` changes the arguments of every command at random and checks that a refused one gives a
complete error and leaves the project as it was ([how](../../tests/fuzz/README.md)).
