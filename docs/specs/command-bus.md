# Spec: command bus, control protocol and MCP adapter

**Status:** Implemented. Interface changes go through an ADR.
**Decision record:** ADR-0007, ADR-0063, ADR-0077, ADR-0079, ADR-0110.
**Libraries:** `libs/command-bus` (`supple::cmd`), `libs/control-protocol`
(`supple::rpc`), `mcp/` (`supple::mcp`). All run on the model thread only
(transports marshal requests onto it). Depend on core-json and core-schema.

---

## 1. Commands

### 1.1 Naming

`<noun>[.<noun>].<verb>`: lowercase segments `[a-z][a-z0-9-]*` joined by
dots. **No underscores** (so the MCP mapping `.`→`_` is reversible). Verbs:
`add`, `remove`, `get`, `set`, `list`, `describe`, `move`, `rename`,
`merge`, `render`, `analyze`, `compare`, `load`, `save`, `scan`, `reset`.
Examples: `plugin.load`, `patch.merge`, `track.add`, `fx.param.set`,
`render.stems`. Names are permanent once released.

### 1.2 Declaration

```cpp
namespace supple::cmd {

enum class Kind : std::uint8_t { Query, Edit, Action };
enum class Exposure : std::uint8_t { McpTool, McpExec, Internal };

struct ErrorSpec { std::string code; std::string when; std::string hint; };

struct Example {
    std::string title;         // "Set a cutoff with a unit string"
    json::Value args;
    json::Value result;        // expected; strings "<any>" match any value
    std::string fixture;       // named fixture the example runs against
};

struct NoArgs {};
struct Empty {};

struct CommandMetadata {
    CommandMetadata() = default;
    CommandMetadata(std::string commandName, Kind commandKind,
                    Exposure visibility = Exposure::McpExec);

    std::string name;
    int version = 1;
    Kind kind = Kind::Query;
    Exposure exposure = Exposure::McpExec;
    std::string summary;       // imperative, ≤ 80 chars: "Merge a partial patch into a plugin instance."
    std::string description;   // when/why to use; limits; related commands
    std::string mcpHint;       // optional brief usage for dedicated tools (§4.2)
    std::vector<std::string> tags;
    std::vector<ErrorSpec> errors;
    std::vector<Example> examples;          // ≥ 1 required for every non-Internal command
};

// Canonical defaults for NoArgs ("no_args"), Empty ("empty") and raw
// json::Value (schema::any()); commands may override either field.
template <class T> schema::Schema<T> commandSchema();

template <class Args, class Res>
struct Command : CommandMetadata {
    using CommandMetadata::CommandMetadata;
    schema::Schema<Args> args = commandSchema<Args>();
    schema::Schema<Res> result = commandSchema<Res>();
    std::function<Status(Args&, Context&)> resolve;  // optional selector resolution to IDs
    std::function<Result<Res>(const Args&, Context&)> run;
};
}
```

`Command` and `CommandInfo` inherit their descriptive fields from `CommandMetadata`. Custom argument or result types must supply explicit schemas (asserted by `Registry::addInfo`); raw JSON handlers may override the `schema::any()` default with a narrower schema. Published JSON command schemas and wire contracts are unchanged.

`Context` is supplied by the host application (sandbox, engine) through `Host::makeContext` and carries typed services registered with `Context::provide`. The dispatcher adds `const Registry`, `JobManager` and `Dispatcher` before running a handler.

```cpp
class Context {
  public:
    const Origin& origin() const;
    template <class S> void provide(S& service);
    template <class S> bool has() const;
    template <class S> S& service() const;            // asserts presence and constness
    void warn(std::string code, std::string message, std::string path = {},
              std::string reason = {});
    const std::vector<Warning>& warnings() const;
    void setResolvedArgs(json::Value value);
    const std::optional<json::Value>& resolvedArgs() const;
    std::optional<json::Value> takeResolvedArgs();
    class InvocationScope;                            // restores outer resolved args on nested invoke
};

struct Origin {
    enum class Type : std::uint8_t { Ui, Lua, Mcp, Rpc, Test, Internal, Agent } type;
    std::string client;   // "claude-code", "gui", "script:tidy.lua"
    std::string agent;    // agent/session label if any
    std::string gesture;  // non-empty UI gesture key for coalesced undo
};
```

Commands that accept object selectors use `Ref` (an ID string or selector object) resolved through a host-provided `RefResolver` inside the optional `Command::resolve` hook. Resolution mutates the decoded `Args` to stable IDs and stores the resolved JSON on `Context` for logging and replay history. A handler may call another command directly through `CommandInfo::invoke` on its own `Context`. `Context::InvocationScope` saves and restores the outer resolved arguments on every exit path, so the command log and `Host::invoked` keep the caller's command and arguments without recording the inner call separately.

`Edit` commands mutate host state through services (the engine's
`EngineApp` and `EditTxn` make them pure `(Session, Args) → Session` functions under
the hood, ADR-0008). The bus itself is state-agnostic.

### 1.3 Registry

```cpp
class Registry {
  public:
    template <class Args, class Res> void add(Command<Args, Res>);   // asserts: name rules, unique (name, version), ≥1 example unless Internal
    const CommandInfo* find(std::string_view name, int version = 0) const;  // 0 = latest
    std::vector<const CommandInfo*> all() const;                     // sorted by name, then version
    Error unknown(std::string_view name) const;                      // command.unknown with closest names
    json::Value exportJson() const;                                  // registry document (§1.6)
};

struct CommandInfo : CommandMetadata {
    using CommandMetadata::CommandMetadata;
    std::uint32_t id = 0;                       // registration index for crash breadcrumbs
    json::Value argsSchema, resultSchema;       // JSON Schema 2020-12
    Status validate(const json::Value& args) const;
    Result<json::Value> invoke(const json::Value& args, Context&) const;
    std::function<Status(const json::Value&)> validateResult;
};
```

Each registered `CommandInfo` lives behind an immutable `std::shared_ptr<CommandInfo>`. Copying a `Registry` shares all existing schemas, examples and handlers while allowing the copy to register additional commands (such as the GUI copying the engine registry to append UI commands). In the engine, `supple::engine::engineCommands()` exposes one process-wide immutable registry reused by project file step validation, headless dispatch, the GUI and benchmarks. Underneath, `core-schema` shares immutable schema descriptors across fluent modifiers and compiles regex patterns once on first match with `std::call_once`, keeping shared registries cheap to copy and safe for concurrent readers.

The library registers its own meta commands: `registry.list` (filter by
tag/kind/text/group; returns name, version, kind, summary, exposure), `registry.describe`
(one command: full schemas, errors, examples) and `registry.groups` (the command groups, one
line each). All `Query`, `McpExec`.

*Groups.* A command's group is the part of its name before the first `.` (the whole name for
one without a dot: `batch`). Each binary declares one line per group beside its commands
(`Registry::describeGroup(prefix, summary)`, at most 70 characters, once per group; the library
declares `registry`, `batch` and `job` itself). `registry.groups {group?}` returns
`{groups: [{name, count, summary}]}` for the groups that have a public (not `internal`)
command, by name, `count` being those commands (a command with several versions counts once);
`group` narrows it to one. `registry.list {group}` lists one group's commands, every version
and every exposure as before. A `group`, `kind` (`query`, `edit` or `action`) or `tag` that does
not exist is an error, never an empty list: `command.unknown_group` at `/args/group` (also from
`registry.groups`) or `command.invalid_args` at `/args/kind` or `/args/tag`, the hint naming the
valid values. When an unknown group matches a group's name ignoring
ASCII case, or at least three characters match part of a group's summary,
the hint first suggests a group to describe. The command still fails.
A search that matches nothing public (internal commands, which the list still shows, do not count) carries `filters` (the ones given)
and, for a `text`, `groups`: the groups other than the `group` searched whose line has the word,
for the wrong group is what the pointer is for. `Registry::groupInfos()` and `Registry::groups()` let a test
say which prefix has no line and which line has no commands (each binary's tests fail on both).
`exportJson` carries the lines as `groups: {prefix: summary}`. The Markdown reference for the
skill is split by group: `registry --markdown-dir DIR` writes `index.md` (the groups, one line
each, linked) and `<group>.md` (every public command of the group with its arguments, result,
errors and examples) for each group with a public command, plus `<group>.results.md` for a
group with a result too large to print whole (§1.6). Internal commands are left out of
the reference, as of the index and the MCP tools: they stay registered and callable, and
`registry.list`, `registry.describe` and the registry export still show them;
`skill/generated/{engine,sandbox}/` holds them and the drift tests compare the whole tree, its
file list included. (`registry --markdown` still prints the one long reference.)

Each `registry.list` row identifies one registered command version. `exposure`
is `mcp-tool`, `mcp-exec` or `internal`, matching that version's declaration.
Filters retain all five fields. This additive protocol-1 extension (ADR-0079)
lets consumers select tool definitions without fetching every full description.

### 1.4 Dispatch

```cpp
struct Invocation {
    std::string command;          // "patch.merge" or "patch.merge@1"
    json::Value args;             // object; absent = {}
    Origin origin;
};

class Dispatcher {
  public:
    Dispatcher(const Registry&, Host&);
    Result<json::Value> execute(const Invocation&);
};

class Host {    // implemented by the application
  public:
    virtual ~Host() = default;
    virtual Context makeContext(const Origin&) = 0;
    virtual Result<std::uint64_t> beginTransaction(const Origin&, std::string_view label) = 0;
    virtual Status commitTransaction(std::uint64_t) = 0;
    virtual Status rollbackTransaction(std::uint64_t) = 0;
    virtual Result<std::function<Status()>> invocationSavepoint() { return {}; }
    virtual void log(LogRecord) = 0;                                       // audit/command log (§1.7)
    virtual void emit(std::string_view topic, json::Value payload) = 0;    // events (§3)
    virtual void commandFinished() {}
    virtual bool actionTransactional(std::string_view) const { return false; }
    virtual void invoked(std::string_view command, int version, const json::Value& args, Kind) {}
    virtual void stopJobs() {}
    virtual void dispatcherAttached(Dispatcher*) {}
    virtual void workQueued() {}
};
```

`Dispatcher::execute` runs through one prepared-call path on the model thread.

1. Run any active scoped admission checks installed via `Dispatcher::guarded` (these apply to nested batch and Lua calls as well).
2. Resolve the command name and optional `@version` (`command.unknown` with up to three closest names in the hint, or `command.version` listing available versions).
3. Decode and validate `args` once through `CommandInfo::prepare` before opening any transaction. Failure returns `command.invalid_args` with all schema errors in `details` and `/args`-prefixed paths. Show the first detail’s path and hint in the outer hint when they fit in 300 bytes and it has a hint. Success produces a synchronous `Prepared` call holding decode warnings and the decoded typed input (`CommandInfo::validate` and `CommandInfo::invoke` share this same path).
4. Reject non-transactional `Action` commands and nested `batch` calls inside an open transaction (`batch.not_transactional`).
5. Wrap top-level `Edit` commands in a single-step transaction (`transact`). Inside an open transaction or batch, request a host `invocationSavepoint()` before running the command. Capture failure refuses the invocation.
6. Run the prepared call inside `Context::InvocationScope`, emit its decode warnings, run optional `resolve`, run the handler, and encode the output through the result schema. Handler errors pass through with their own codes, with any leading-slash `path` that does not already start with `/args` prefixed by `/args` (a handler path may be a text locator such as `take.comp`'s `/members/<track id>[/items/<item id>]`, delivered as `/args/members/...`, which consumers read as text without resolving against the input).
7. Validate the encoded raw output with `CommandInfo::validateResult` before recording `Host::invoked`. A mismatch returns `command.bad_result` and triggers savepoint restoration.
8. On failure inside a transaction, run the savepoint restore closure. If restoration itself fails, attach the restore error to `details` and poison the outer transaction so it rolls back with `transaction.restore_failed` even if a script catches the invocation error. Subsequent calls in a poisoned transaction fail immediately until the outer transaction ends.
9. After transaction commit and on success, append any context warnings, move a `LogRecord` into `Host::log(LogRecord)`, flush job events and posted work (`flushJobEvents`), and call `Host::commandFinished`.

Successful replies may have a `warnings` array. After validating the raw
handler result and committing any transaction, dispatch appends each
`Context::warn()` diagnostic, including argument-decoder warnings, as
`{code: string, message: string, path: string}`, with `reason: string`
where the warning's code names its causes: a short fixed word for this
cause, listed with the code (session-model.md for `modulation.not_copied`
and `modulation.removed`), so a client branches on it rather than on the
message. It is left out when empty. The path is preserved as
supplied: decoder JSON Pointers are relative to the arguments object;
handler paths identify arguments or documents as that command describes.
An empty path is global, and non-pointer source positions are unchanged.

Command-owned warnings remain first (strings and richer objects included).
A matching command diagnostic with the same code, message and path already
reports a context warning, so dispatch does not duplicate it. Other context
warnings follow in emission order. An existing non-array `warnings` value
is retained as the first array entry when context warnings are added. For
non-object results, a warning-bearing reply is
`{result: <original value>, warnings: [...]}`. With no context warnings,
replies retain their original shape. Failed invocations use the existing
structured Error contract, without a success warning payload.

The registry's result JSON Schema includes optional
warning metadata: `warnings: {type: "array", items: {type: "object"}}`,
without repeating the entry fields or their description per command. Legacy
non-object command warnings retain mixed item schemas. The shared entry
shape is defined above and in the generated reference header; MCP
`initialize.instructions` states it once for both server deployments.
`validateResult` continues to validate the raw handler output before this
metadata is added; handlers cannot hide invalid results behind warnings.
Lua receives the same result table, MCP emits the same object as structured
content and JSON text, and RPC places it in the JSON-RPC `result`. This is
an additive extension of protocol 1 (ADR-0063).

### 1.5 `batch`

Registered by the library, `Kind::Edit`, `McpTool`.

```json
{
  "label": "Bass patch: darker, shorter release",
  "steps": [
    { "command": "plugin.load", "args": { "plugin": "com.suppleaudio.marram" }, "as": "synth" },
    { "command": "patch.merge", "args": { "instance": "${synth.instance}", "patch": { "params": { "filter1.cutoff": "800 Hz" } } } },
    { "command": "render", "args": { "notation": "1: C2:q r:q C2:q r:q", "analyze": "summary" }, "as": "r1" }
  ]
}
```

- The batch object permits only `label` (optional string) and `steps`
  (required array). Each step permits only `command` (required string),
  `args` (optional object) and `as` (optional string). Structural validation
  aggregates errors across the batch and its steps before any transaction
  begins: `command.invalid_args` carries individual schema errors in
  `details`, with `/args`-prefixed JSON Pointer paths and closest-member
  hints for misspelled keys.
- Steps run in order inside **one transaction** (one undo step in the
  engine). If any step fails, the transaction rolls back and the error is
  `batch.step_failed` with `path` `/steps/<i>` (and the step's own error in
  `details`, its paths prefixed with `/steps/<i>/args`).
- **Step references:** a string that is exactly `"${<name>.<path>}"` is
  replaced, before that step is validated, by the value at `<path>` (dot
  separated keys / array indices) in the result of the earlier step with
  `"as": "<name>"`. Unknown names/paths → `batch.bad_reference` with the
  available names. References are the only templating; there is no
  expression language.
- All steps are resolvable before running (`command` names checked first,
  so a misspelled step fails before anything runs).
- Result: `{"label": …, "results": [ … one per step … ]}`. Each step's
  warnings stay at `results[i].warnings`, including warnings from queries;
  they are not duplicated in a batch-wide list.
- `Query` commands are allowed inside batches (they see earlier steps'
  effects). `Action` commands are allowed only if the host declares them
  transaction-safe (the sandbox's `render`/`analyze` are).
- Limits: ≤ 256 steps.

### 1.6 Registry export

`exportJson()` →

```json
{
  "schema": "supple.command-registry/1.0",
  "product": "<name from product.h>", "version": "<version>",
  "groups": { "<group>": "<its one line>", … },
  "commands": {
    "patch.merge@1": { "name": "patch.merge", "version": 1, "kind": "edit", "exposure": "mcp-tool",
                        "summary": "…", "description": "…", "tags": [...],
                        "args": { JSON Schema }, "result": { JSON Schema },
                        "errors": [ {"code", "when", "hint"} ], "examples": [ … ] }
  }
}
```

Generators (each a function in the library, deterministic output, committed
results checked by a drift test):

- `mcpTool(metadata, input)` builds a single definition from command metadata and its
  argument schema. The socket proxy and direct server use the same builder.
- `mcpToolList(registry, bool allTools = false)` — dedicated MCP definitions (§4.2);
  false selects McpTool, true selects every non-Internal command.
- `markdownReference(registry)`: the whole reference as one text (`registry --markdown`): per
  public (not Internal) command, heading, summary, description, an args table (field, type,
  unit, range, default, description: the `.doc` line, else a pattern's label, else
  ``Matches `<pattern>`.``), the result
  schema as exported (a typed result lists every member, those that may be absent left out of
  `required`), errors with hints, examples as JSON.
- `markdownIndex(registry)` and `markdownGroup(registry, group)` split it by group, and
  `writeMarkdownDirectory(registry, dir)` writes `index.md` and `<group>.md` for each group
  with a public command → `skill/generated/{engine,sandbox}/` (`registry --markdown-dir`); the
  drift tests compare the whole tree, its file list included. A group file prints a result
  schema whole while its canonical JSON fits `kMarkdownResultBudget` (8000 bytes). A larger one
  (such as `music.check`'s typed result or its job ticket) gets, per shape of a top-level
  `oneOf`/`anyOf` (title, type and description, so a job form says when it is returned), a
  table of its top-level fields (field, type, required, description with unit, range and
  choices), and a link to `<group>.results.md#<command anchor>`. That flat sibling file
  (`markdownGroupResults`) lists every field of each such result, nested ones as paths
  (`a.b`, `a[].b`, `a.<key>`), each section linking back. `index.md` links it beside the
  group. The exact schema stays in `registry.describe`, the registry export and
  `registry --markdown`, which always prints results whole. `writeMarkdownDirectory` removes a
  `<group>.results.md` its group no longer needs, so rerunning into a directory yields the same
  tree.
- `groupIndex`, `rowIndex` and `unknownGroup`: the answers `describe` and `registry --groups` /
  `--group` give (§1.3, §4.2); not generated files.
- `luaStubs(registry)` → LuaLS annotations (`skill/generated/*.lua`).

### 1.7 Command log

Every executed invocation (including each batch step) builds a `LogRecord`
containing `seq`, `time_ms` (from the host clock, fixed in tests), `origin`,
`command`, `version`, `args` (moving resolved arguments from `Context::takeResolvedArgs()`
when present), `ok`, `errorCode`, `resultDigest` and `duration_us`.
`resultDigest` is formatted directly with `json::writeCompactPrefix(*result, 200)`
so large replies stop serializing at 200 bytes (a prefix may end inside a UTF-8
sequence). `Dispatcher` moves the finished `LogRecord` by value into
`Host::log(LogRecord)` so the host can store it without copying (the sandbox
writes an NDJSON file per session and the engine stores records in its bounded
in-memory log).

### 1.8 Examples are tests

`runExamples(const Registry&, FixtureFactory, FixtureAvailable = {})` (test
helper in the library) executes every example against
`factory(example.fixture)`, calling `Host::setupFixture(dispatcher, example.fixture)`
before running the command, and checks the result matches (`"<any>"`
wildcards allowed). Every `Example` of every non-Internal command must pass.
Each application registers its fixtures. `available(fixture)`, when given,
says whether this build can provide a fixture, and examples whose fixture it
cannot are skipped (such as `dsp_player_editor`, a script player with its editor,
in builds without a GUI like the `rtsan` preset). Editor-enabled builds run
its PNG and pointer examples on Linux, macOS and Windows, and CI requires the
native offscreen renderer to succeed. The binary `dsp_player_export` fixture runs
on Linux, macOS and Windows. Deterministic registry, MCP tool and Markdown
outputs are checked against committed goldens under `libs/command-bus/tests/golden/`.

### 1.9 Error encoding and codes owned by the bus

`cmd::encodeError(const Error&, ErrorFormat = ErrorFormat::Command)`
(`supple/cmd/bus.h`, `src/bus.cpp`) recursively encodes `code`, `message` and
nested `details` in one place:

- `ErrorFormat::Command` (default — command results, scan-report
  details and events): always emits `path` and `hint`; omits `line`/`column`.
- `ErrorFormat::Rpc` (`libs/control-protocol` and job snapshots): always emits `path` and `hint`;
  includes `line` and `column` when `error.loc` is set.
- `ErrorFormat::Cli` (`cmd::cli::print(const Error&)`): includes `line` and
  `column` when `error.loc` is set; omits empty `path` and `hint`.

Bus error codes: `command.unknown`, `command.version`, `command.invalid_args` (also an unknown
`registry.list` `kind` or `tag`), `command.unknown_group` (a `group` that no public command
has across `registry.list`, `registry.groups` and MCP `describe`), `command.bad_result`,
`transaction.restore_failed`, `batch.step_failed`, `batch.bad_reference`,
`batch.too_many_steps`, `batch.not_transactional` (an Action that is not
transaction-safe inside a batch), `cli.invocation`, `rpc.*` (§3), `mcp.*` (§4).

### 1.10 Jobs and posted work

`Dispatcher` owns a thread-safe `JobManager` and installs a waker calling
`Host::workQueued()` after releasing the job store lock whenever an event is
queued. Handlers create jobs via `ctx.service<JobManager>().create()` and return
the job ID while host-owned workers run off the model thread. `~Dispatcher` calls
`Host::stopJobs()` so workers stop and join before the `JobManager` is destroyed.

- `job.get` reads status and progress (`job.status` is an alias). `job.cancel`
  marks a job cancelled immediately and sets its cancellation flag. `job.wait`
  blocks up to `timeout_s` seconds (default and cap 30, reporting
  `timeout_clamped_s` when clamped) while flushing posted service work so
  completions can finish on the model thread.
- Progress events throttle to 2 Hz while retaining the latest progress snapshot.
  `JobManager::fail` and `cancel` accept an optional partial `result` (such as
  files already written by a render job) so failed or cancelled snapshots can
  carry both `error` and `result`.
- `JobManager::Retention::Transient` is for work with an in-process owner,
  such as a debounced editor check. The owner calls `release(id)` after reading
  the result or abandoning the work. Release also signals cancellation. These
  jobs emit no progress or completion events and consume none of the public
  history budget. Releasing a public job has no effect.
- `Dispatcher::post(label, work, PostKind)` queues model-thread follow-up work
  and wakes the host via `Host::workQueued()` outside the queue lock.
  `Dispatcher::flushJobEvents()` drains posted work and pending job events after
  every `execute()` and on loop ticks, emitting `bus.post_failed` if a posted
  callback returns an error. Work posted with `PostKind::Edit` (such as a render
  job's `add_to_project` import) stays queued while a `transact()` transaction
  is open so a batch or script waiting in `job.wait` sees the job finish without
  pulling the import into its own undo step or rollback. `PostKind::Service` runs
  at any flush.

### 1.11 Shared CLI helpers (`supple/cmd/cli.h`)

`supple::cmd::cli` (`libs/command-bus/src/cli.cpp`) is shared by `<slug>-engine`
and `<slug>-sandbox`:

- `arguments(argc, argv)` sets binary stdio mode on Windows and returns the
  argument vector; `inputDescriptor()` / `outputDescriptor()` expose portable
  stdio descriptors.
- `print(const json::Value&)` writes canonical JSON plus a newline;
  `print(const Error&)` writes `encodeError(error, ErrorFormat::Cli)`.
- `showRegistry(registry, args, usage)` handles `registry` with no flag (JSON
  export), `--markdown`, `--mcp-tools`, `--markdown-dir DIR`, `--groups`,
  `--group NAME` and `--lua`.
- `execute(dispatcher, request, example)` dispatches a parsed JSON object
  carrying `batch` or `command` (plus optional `args`) with
  `Origin{Rpc, "cli", ""}`, returning `cli.invocation` when neither key is
  present (the caller verifies an object before opening a session).

---

## 2. Conventions for command designers

- **Units:** numeric args with physical meaning declare `.unit()` and accept
  unit strings.
- **References:** object references accept an ID string or a selector
  object; the `Ref` schema type (in command-bus) resolves via a host service
  and errors with candidates on ambiguity.
- **Results** are compact: return IDs and the few fields an agent needs next,
  not whole objects; offer `detail` args (`summary` / `full`) where outputs
  can be large.
- **Idempotence:** `set`/`merge` commands are idempotent; `add` returns the
  new object's ID.
- **Descriptions** say when to use the command, what it does not do, and
  which command to use instead.

---

## 3. Control protocol (`libs/control-protocol`)

- **Transport:** Unix domain stream socket at
  `$XDG_RUNTIME_DIR/<slug>/<instance>.sock` (directory 0700, socket 0600).
  Without `XDG_RUNTIME_DIR` (some MCP clients start servers with a reduced
  environment) the root is `/run/user/<uid>` when that is a private
  directory of the user, else `/tmp` (`paths::runtime()`). macOS uses
  `TMPDIR`, else the per-user temporary directory it normally names; Windows
  uses `LOCALAPPDATA\Temp`, else the native temporary directory (by default
  the same folder).
  Before binding, the product runtime directory itself must be a real directory:
  POSIX opens it without following links, checks the effective user's ownership,
  and applies 0700 through that handle; Windows refuses reparse points and retains
  inherited directory ACLs (ADR-0035). A refusal returns `rpc.path`, names the
  directory and explains how to choose a private owned directory without aliases.
  This checks the product directory, not every ancestor or arbitrary explicit
  socket parent. Endpoint-lock acquisition never waits (ADR-0089).
  Accepted connection descriptors are nonblocking and close-on-exec.
  Framing: one JSON value per line (UTF-8, `\n`-terminated, compact JSON; no
  embedded newlines), max 16 MiB per message.
- **JSON-RPC 2.0.** Request `{"jsonrpc":"2.0","id":…,"method":"<command>","params":{…}}`;
  `method` is a command name (optionally `@version`). Notifications from
  clients (no `id`) are rejected with no response (logged). JSON-RPC array
  batches are rejected with `-32600` and a hint to use the atomic `batch`
  command.
- **Errors:** `-32700` parse error, `-32600` invalid request, `-32601`
  method not found, `-32602` invalid params, `-32000` command error. `data`
  is always `cmd::encodeError(error, ErrorFormat::Rpc)` (`code`, `message`,
  `path`, `hint`, optional `line`/`column`, recursive `details`).
  Invalid request ID types receive `id: null`, never the invalid value; a valid
  ID is preserved when another envelope field is invalid. MCP follows the same rule.
- **Handshake:** `rpc.hello {"client": "...", "agent": "...", "protocol": 1}`
  → `{"server": "<slug>", "product": "<name>", "version": "...",
  "protocol": 1, "commands": N}`; required before other methods. Sets the
  connection's `Origin` (type `Rpc`, or `Mcp` when the MCP proxy connects).
- **Events:** `rpc.subscribe {"topics": ["session.changed", …], "filter": {…}}`
  → `{"subscription": "sub_1"}`; server pushes
  `{"jsonrpc":"2.0","method":"event","params":{"subscription":"sub_1","topic":…,"payload":…}}`.
  `rpc.unsubscribe {"subscription": …}`. Per-connection bounded outbound
  queue; on overflow the connection gets one `event.dropped` notification
  with a count, never blocking the model thread.
- **Threading:** a small I/O thread per server accepts connections and
  frames messages; requests are posted to the model thread's queue and
  answered in order per connection.

The synchronous `rpc::Client::connectionGeneration()` returns zero when it is
disconnected, including when a nonblocking probe observes a closed peer. A live
connection has a generation incremented after every successful `rpc.hello`
connection handshake, including automatic reconnects. Closing the client does
not reset the counter. Observation consumes no data and sends no requests;
ordinary `call` retains its existing no-replay transport contract. This lets
adapters refresh peer metadata before relying on cached admission decisions.

---

## 4. MCP adapter (`mcp/`)

- **Protocol:** MCP over stdio (JSON-RPC 2.0, newline-delimited), protocol
  version negotiation per the MCP spec: support `2025-06-18` and newer
  revisions that are backward compatible; reply with the client's requested
  version if supported, else the newest supported. Capabilities: `tools`; the proxy declares
  `tools.listChanged: true`. `ping` supported. `logging`/`resources`
  later.
- **Envelopes:** validate JSON-RPC fields before suppressing replies to valid
  notifications. Malformed objects without `id` receive Invalid Request
  (`-32600`) with `id: null`; `params`, when present, must be an object or
  array. Array params in requests to this adapter return Invalid params
  (`-32602`).
- **Deployments:** in-process (`mcp::Server` wraps a `Dispatcher` directly —
  the sandbox or engine CLI `--mcp` mode) and proxy (`<slug>-mcp` forwarding to a
  control-protocol socket).

### 4.1 Tool naming

Tool name = command name with `.` replaced by `_` (`patch.merge` →
`patch_merge`); `@version` is not exposed (tools always call the latest
version). Generic tools: `describe` (→ `registry.groups`/`registry.list`/`registry.describe`),
`exec` (→ one invocation or a batch: `{"command", "args"}` or
`{"batch": {...}}`), and in the engine, `query`.

### 4.2 Tool definitions

Both `<slug>-mcp` and `<slug>-engine --mcp` accept `--tools core|all`,
defaulting to `core`; invalid or missing values fail with usage (exit 2).
Core lists only `McpTool` commands; `all` lists every non-Internal command,
including existing `McpExec` commands. Both use the latest command version.
The sandbox exposure declarations and the GUI's additional `gui.selection`
context query are unchanged.

The proxy makes one `registry.list` request, selects the latest version of
each command, then fetches exactly one `registry.describe` per dedicated tool
selected by the chosen mode. Its startup command-request count is therefore
`1 + dedicated tools` (excluding RPC handshakes). Internal commands are never
hydrated at startup. Kind metadata from the full index supports `query` for
commands outside the dedicated set. A named `describe` fetches its full contract
on demand; `exec` forwards directly to the dispatcher for validation and
execution without a schema-prefetch request. The describe index (below) carries only names,
kinds, summaries and group lines; the full index is fetched only as the proxy's startup list.

The proxy requires a valid exposure on each latest index row. Missing or
unknown values fail startup with `mcp.registry` at `/commands` and a hint to
update the running application and proxy to matching versions, rather than
silently fetching every description. Older proxies can ignore the added field.

The engine core is exactly these 49 commands, plus `describe`, `exec`, `query`:

```
project.get project.open project.save session.describe
music.examples music.list music.write
rack.add rack.list rack.get rack.patch rack.probe module.list dsp.check
track.add track.set track.list track.remove
item.add item.set item.remove midi.write midi.get
fx.add fx.describe fx.patch.get fx.patch.merge fx.remove plugin.list
route.add env.add env.points.set tempo.set modulate
transport.play transport.stop transport.seek
render.mix render.audition analyze.track analyze.render analyze.compare
branch.create branch.switch branch.diff branch.merge history.undo batch engine.start
```

All other formerly dedicated engine commands use `McpExec`. Every command
remains callable via `exec`, read-only commands via `query`, and discoverable
via `describe`. The complete core `tools/list` JSON-RPC frame (UTF-8, including
newline) must be at most 60,000 bytes; tests pin both this budget and the set.

Each dedicated definition starts its `description` with the command summary, so
clients indexing just the first sentence can find the action. Append the command's
`mcpHint` when supplied, otherwise the full description, skipping empty or identical
text. A nonempty hint travels as `mcp_hint` with the full command metadata for the
proxy. The index stays small and `describe` retains the full usage text.

The other fields are `name`, `title` (summary), `inputSchema` (args JSON Schema,
with `x-unit` hints folded into field descriptions because clients ignore
unknown keywords: `(dB)` after core-schema's own note that quantity strings are
range-checked, which also replaces the redundant `x-unit-strings` flag, or
`(dB; accepts quantity strings)` for a schema without that flag), and
`annotations` (`readOnlyHint` for Query, `destructiveHint: false` for Edit —
undoable — and `idempotentHint` where true).
Dedicated definitions omit `outputSchema` in both modes and deployments;
`describe` still exposes the result schema (complete unless the answer would exceed its
budget; then a compact view pointing to the complete one, below), and results still carry
structured content. MCP 2025-06-18 Tools / Output Schema makes the schema
optional and Structured Content permits JSON-object results independently:
<https://modelcontextprotocol.io/specification/2025-06-18/server/tools>.

*Describe, in three steps.* An agent reads what it needs and no more:

1. `describe {}` returns the groups (§1.3), one line each:
   `{columns: ["group", "count", "summary"], groups: [[<group>, <count>, <summary>], ...],
   hint}`, by group name; `count` is the group's public commands and `summary` its line (at
   most 70 characters). Budget: under 5,000 UTF-8 bytes (compact JSON) and at most 60 groups.
2. `describe {group: <name>}` returns that group's commands:
   `{columns: ["name", "kind", "summary"], namespaces: {<group>: [[<name>, <kind>,
   <summary>], ...]}}`, in the registry's name order; the public commands only (not
   `internal` ones); summaries at most 80 characters. Budget: under 4,000 bytes for any group.
   An unknown group is `command.unknown_group` at `/group`, its hint listing the groups.
3. `describe {command: <name>}` returns `registry.describe`'s answer: full args/result
   schemas, errors, examples and command metadata. Budget: under 16,000 bytes for any command
   (`cmd::kDescribeCommandBudget`). An answer over it keeps everything but `result` whole and
   replaces `result` with a compact view of the result schema (`cmd::compactDescribe`), adding
   `result_view: "compact"` and a `hint`. The view keeps each schema's `title`, `type`,
   `description`, `enum`/`const`, enumerating patterns (`^(audio|midi)$`), `oneOf`/`anyOf`,
   `items` and `required`, and drops strictness and long patterns. It spells out object
   properties as deep as fits (from six levels down to the top level), each deeper object
   listing only its field names as `fields`; if the top level alone does not fit, each object
   of the result becomes `{title, description, columns: ["field", "type", "description"], rows,
   required}` with a type phrase per field (`integer`, `array of object`,
   `string (audio|midi)`). Every top-level field is always named. The hint names the step taken
   and where the full schema is: `exec` of `registry.describe {command: <name>@<version>}`, the
   registry export (`<slug>-engine registry`) and the generated Markdown reference
   (`skill/generated/<host>/<group>.md`, whose results over `kMarkdownResultBudget` list every
   field in `<group>.results.md`, §1.6). The compact view is only what `describe` shows:
   replies are validated against, and the registry export, `registry.describe` and
   `registry --markdown` carry, the full schema. A large result schema is therefore no reason to shorten
   its field descriptions; large argument schemas and docs still count against the budget.

`tag`, `kind` and `text` (names and summaries, ASCII letters in either case: `automate` finds
"Automate a parameter") search across all groups, alone or with `group`,
and answer in the step-2 shape. At most 60 rows come back; a longer answer is never cut
silently: it carries `truncated: true` and a `hint` to narrow the filter with `group`, `kind`,
`tag` or a longer `text`, and no count. An answer with no rows carries a `hint` too, fitted to the filters given (it names them; it
explains text search only when a `text` was given; inside a group it says `describe {group}`
alone lists the whole group), and names the other groups whose line has the word. An unknown `group`, `kind` or `tag` is the error above. Search budget: under 6,000 bytes. Tests with the real
registries (`engine.cli-numbers`) fail with the name of the group or command that breaks a
budget; split the group or shorten its summaries rather than raising a budget. The command line
shows the same answers: `<slug>-engine registry --groups` and `registry --group NAME` (and the
sandbox's). The old whole-registry `describe {}` (`namespaces` for every command, about 25 KB)
is gone. `<slug>-engine registry` is the complete document. The opening 512 characters of
`initialize.instructions` identify the host, distinguish tool names from dotted registry
names and explain discovery and execution. Engine instructions also point to
`session_describe` and `query`. Both `describe` and `query` carry `readOnlyHint: true`.

### 4.3 Calls and results

The adapter validates the generic describe/exec/query envelopes against their
advertised member names, types and required fields before invoking any command.
An invalid envelope returns structured `mcp.arguments` with the offending
`/arguments/...` path and a corrective hint. A present batch does not bypass
validation of sibling fields. The inner command still uses dispatcher validation.

`tools/call` → dispatcher `execute` with `Origin{Mcp, client name from
initialize, agent}`. Every valid `initialize` replaces the client and agent
identity; an absent `_meta.agent` clears the agent. Present `clientInfo` and
`_meta` must be objects;
present `clientInfo.name`, `clientInfo.version` and `_meta.agent` must be strings.
Invalid identity fields return Invalid params before changing the accepted
identity or sending a new handshake. The proxy forwards the accepted
identity in its RPC handshake. Success: `structuredContent` = result JSON
when the result is an object (MCP structured content is an object) and
`content: [{"type":"text","text": <compact JSON of the result>}]`. Failure:
`isError: true`, `content: [{"type":"text","text": <error rendered as
"code at path: message\nHint: hint" plus details>}]`, `structuredContent` =
the Error JSON. Protocol-level problems (unknown tool) are JSON-RPC errors
per MCP.

The proxy checks its RPC connection generation before consulting cached tool
names or query kinds. A disconnected peer is detected with a nonblocking,
non-consuming socket probe; explicit and automatic reconnects both change the
generation. After reconnect it fetches `registry.list` once. An identical index
retains the existing definitions without a notification or description requests.
A changed index stages fresh kinds, dedicated-tool mappings and descriptions
for the selected mode, then replaces them together. Failed or interrupted
refreshes leave catalogue admission invalid until a later refresh succeeds.

After initialization, a successful changed-index refresh queues
`notifications/tools/list_changed` (JSON-RPC 2.0, no id) on the existing MCP
stream. `serve` drains and flushes notifications before the triggering request's
response; embedders using `handle` must drain `takeNotifications()` after each
call. Multiple pending changes may coalesce into one notification. In-process
catalogues are fixed and omit the `listChanged` capability. MCP Tools /
[List Changed Notification](https://modelcontextprotocol.io/specification/2025-11-25/server/tools#list-changed-notification)
says servers advertising that capability SHOULD notify when their tools change.

*Audio content* (ADR-0105). A render result asked for `include_audio` names
its files in `inline_audio: [{path, mime_type, bytes}]`
(`supple/cmd/inline_audio.h`; never the audio itself, so `exec` over RPC, the
CLI and the GUI see a small result). For `render`, `render.mix`,
`render.stems`, `render.regions`, `render.audition`, `music.preview` and
`midi.preview` only (dedicated tool or `exec`, any `@version`, outside
`batch`), the adapter reads each named
file, in order, and appends `{"type":"audio","data":<base64>,"mimeType":...}`
after the text block. The text and `structuredContent` keep the descriptors;
the base64 appears once. The proxy does this too: it runs on the same machine
and reads the files itself, so no audio crosses the 16 MiB RPC frame. A file
is attached only with an absolute path and an extension that matches its
`mime_type` (`audio/wav`, `audio/mpeg`, `audio/ogg`, `audio/flac`,
`audio/aiff`). The command caps what it names at 16 MiB of file bytes and 8
files per result (the rest go to `inline_audio_omitted: [{path, bytes?,
reason}]`, `reason` `too_large`, `too_many` or `unreadable`, with one warning
`render.inline_audio` at `/include_audio`). The adapter charges each block
against the 64 MiB output budget (`wire_size.h`) after the text and structured
copies. A descriptor it cannot attach (unreadable, wrong type, or past either
budget) stops the list there: the blocks before it stay, and the result gains
`inline_audio_error` (Error JSON: `mcp.audio`, or `mcp.audio_too_large` with a
hint to use `preview: true` or a shorter range) at `/inline_audio/<i>`.

A failed invocation proved unsent by local RPC delivery provenance
may be retried once, after refreshing the catalogue and rerouting the original
tool call through current query admission and tool lookup. A sent but unanswered
invocation (`rpc.read`, timeout or interruption) is never automatically replayed,
including edits whose committed result was lost. A sent transport failure may reconnect
and refresh metadata for subsequent calls while returning the original error.

The standalone MCP proxy gives its RPC client twice the command bus's maximum
job-wait duration (currently 60 seconds versus 30). Dispatch and response delivery
therefore have headroom when `job.wait` consumes its full server-side budget.
The generic RPC client's configurable 30-second default and no-resend recovery
contract remain unchanged.

### 4.4 Tests

Fixed-seed schema-derived argument mutations cover all registered engine and
sandbox commands, including nested/optional fields and numeric limits. Rejected
inputs pass through dispatch, must retain structured errors, and must leave
project/session state unchanged. The engine repeats this while recording in both
executors with manual dummy blocks and interleaved saves. Schema-accepted actions
are counted rather than executed without domain fixtures; see `tests/fuzz/README.md`
for the conservative contract oracle and replay output.

`mcp.tests` covers audio content in process and through the proxy: the
base64 round trip, MIME types, block order, `exec`, the command allowlist,
refused descriptors and the size cap (`test_mcp_audio.cpp`).

A scripted MCP client (C++ test or Python tooling in `tests/integration/`)
runs initialize → tools/list → a sequence of calls against the sandbox, and
checks results; its transcript (requests/responses, pretty-printed) is
committed as `docs/demos/mcp-synth-session.md` and drift-tested on Linux
(`mcp.demo`). Native runs retain every structured-result assertion and record
an informational Linux-reference diff; DSP values are deterministic per platform.

## 5. Runtime boundaries, scripting and scheduling

### 5.1 Transport ownership, framing and Lua boundaries

- **Endpoint ownership and CLI serving.** Headless CLIs expose `serve` with
  optional `--instance` (default `default`) and `--socket`, plus `--mcp`.
  `rpc::Server` owns its endpoint through an exclusive non-waiting lock on
  `<socket>.lock` (ADR-0089, `LockFileEx` on Windows) held until shutdown
  unlinks the socket. A held lock or a live connect probe reports
  `rpc.address_in_use`, and only refused or missing sockets are treated as
  stale. The connect probe is nonblocking on every platform. On macOS, a
  connect to a full backlog returns refused just like a dead socket, so a
  listener without the lock is only protected while its backlog has room.
  Failed bind never unlinks the path, and shutdown checks device and inode
  (volume and file identity on Windows) before unlinking. macOS socket paths
  must fit 104 bytes including the terminator, Windows uses AF_UNIX over
  Winsock with UTF-8 paths and inherited user-profile ACLs, and explicit socket
  directories must be private to the user.
- **Per-peer, response and client bounds.** `rpc::Server` scans each read once.
  An NDJSON frame over 16 MiB closes the connection with `rpc.message_size`.
  Each peer can queue 16 requests, 32 MiB of posted request data and 32 MiB
  of unsent output, including 64 KiB reserved for error replies. The server
  pauses `POLLIN` at these limits or while a complete frame awaits room.
  Oversized or queue-exhausting replies return `rpc.response_too_large`
  (`-32000`) with a hint to narrow the query. `rpc::Server` assigns per-topic
  event sequence numbers and publishes only on the model thread. `rpc::Client`
  is synchronous, belongs off the server's model thread, carries source `loc`
  with structured errors, enforces the response size bound before parsing, and
  disconnects after timeout, interruption or framing errors so the next call
  reconnects and repeats `rpc.hello`. RPC distinguishes invalid top-level JSON
  (`-32600`, `id: null`) from malformed `params` (`-32602`, structured
  `rpc.invalid_params` data).
- **MCP framing and versions.** `mcp::Server` supports MCP `2025-06-18` and
  `2025-11-25`, falling back to `2025-11-25` for incompatible newer revisions.
  The reader consumes up to a newline, a 4 KiB service boundary or the end
  of buffered input. It retains at most 16 MiB per line, discards the rest
  of an oversized frame through newline or EOF and replies `-32600`.
- **Lua sandbox boundaries (`libs/lua-bus`).** Dynamic loading uses a text-only
  `load` wrapper for string and reader-function chunks, rejecting modes
  containing `b` with `nil` and an error while preserving chunk names and
  custom environments. `dofile`, `loadfile`, `require` and `package` are
  absent. Initialization, host JSON pushes and raw error decoding guard against
  memory and stack failures. Error decoding bounds host expansion to 1,000,000
  values and 16 MiB of text, counting shared details once per use and returning
  `script.value_too_large` when exceeded. Once the instruction budget expires,
  every subsequent hook check raises until the outermost run returns (a
  deterministic instruction cap is available to embedding tests). The time
  budget excludes time spent inside called commands and counts in-script event
  handlers. `print` and `q.log` keep at most 64 KiB per line with a visible
  ` ... [truncated N bytes]` suffix, and retained logs hold at most 1 MiB of
  text and the configured line limit (default 1000), evicting oldest lines and
  counting evictions in `log_dropped` until script state is discarded
  (truncated lines do not count as evicted). Schema `$ref` resolution uses
  bounded root JSON Pointer lookup with local `$defs` fallback, and LuaLS types
  derive their namespace from generated product metadata.
- **Provider SSE and credentials.** Provider SSE fields are type-checked and
  incomplete streams refuse unless the provider completion marker arrived.
  Credential files publish through an exclusive 0600 temporary file and atomic
  rename.
- **Fuzzing.** A libFuzzer target exercises JSON invocations including batches
  and step references, with a smoke corpus under `SUPPLE_BUILD_FUZZERS=ON`.

### 5.2 Main-thread scheduling and portable wait sources (ADR-0030, ADR-0035)

`ModelLoop::watch(Waitable, pollEvents, callback)` returns a cancellable watch
(retaining POSIX descriptor calls through `Waitable`'s implicit constructor),
and `at(steadyDeadline, callback)` returns a one-shot `Timer`. `run()` polls
the wake source and watched sources until the earliest deadline, or
indefinitely without a timer, and `pump()` handles ready sources without
blocking. Positive sub-millisecond waits round up and huge waits clamp.
Model-thread cancellation suppresses callbacks even within an already-ready
pass, so owners cancel before freeing state or reusing descriptors.
Cross-thread cancellation can leave one callback that already passed its final
check, requiring owner destruction to synchronize with the model thread.
`waitable()` borrows the loop's native wake source (`wakeFd()` remains for
POSIX compatibility and returns `-1` on Windows). Signals write the wake source
directly without invoking an embedding waker, so native embedders watch it even
with no timer active. Windows accepts up to 64 unique manual-reset event
handles including the loop's own wake source.

MCP `Tick` keeps its legacy `fn` and periodic `interval` while optional
`watches` (carrying `source: Waitable`) and `deadline` suppliers select
event-and-deadline scheduling. The descriptor reader polls stdin with those
watches and checks readiness at frame boundaries, every 4 KiB of buffered input
and whenever buffering empties, preventing partial frames or continuous input
from starving asynchronous service. On Windows, the descriptor reader uses a
joined bounded input thread to keep service responsive during partial frames
and targets pipes or file-backed descriptors (interactive console input is a
known limit because `CancelSynchronousIo` may wait for a keypress on teardown).
Windows signal teardown clears the borrowed wake handle and joins lock-free
handler claims before closing the event. Stream overloads remain synchronous
for tests and embedding.

### 5.3 Boundary budgets and FD-backed output (ADR-0087)

- **Explicit local delivery (D4).** `rpc::Client::callWithDelivery` returns
  `{result, delivery}` where `Delivery::Unsent` proves no complete
  newline-terminated command frame was transmitted and `Delivery::Sent` means
  it may have executed. Reconnect handshakes track delivery separately. Plain
  `call` returns only `result` and never retries. Remote structured errors
  preserve their code, path and hint with `Sent` provenance. The proxy retries
  once only on `Unsent` after refreshing and rerouting, never on error-code
  strings or local adapter validation failures.
- **Request ID budget (D5).** RPC and MCP request IDs must fit within 1,024
  bytes of compact serialized JSON including quotes and escape expansion.
  Longer IDs fail with `-32600`, `id: null` and structured `rpc.id_size` at
  `/id` before handshake, dispatch or identity updates. IDs are never
  truncated, ensuring even fallback error frames fit the 16 MiB wire limit.
- **Optional null leniency (D7).** Exported argument schemas describe optional
  members without `null` so callers omit absent fields, while the decoder
  accepts `null` as omitted for LLM caller leniency without relaxing other
  types or numeric bounds on present values.
- **Untrusted JSON value budget (D3).** RPC frames and MCP stdin frames admit
  at most 1,000,000 JSON values (containers and primitives, excluding object
  keys), checked before constructing each value. Excess fails with
  `json.parse.too_many_values` while keeping subsequent newline-delimited
  frames usable. Trusted file loads keep the parser's unlimited default. MCP
  `handle` and transports move parsed requests and params to avoid deep copies
  (lvalue overloads still copy).
- **Global admission (D1).** `rpc::Server` admits at most 1,024 posted
  unexecuted requests and 64 MiB of frame bytes globally across all peers,
  including disconnected ones. Credits return when execution starts or an
  unexecuted closure is destroyed (closure copies share credit ownership).
  Excess live requests fail in bounded I/O preflight with structured `rpc.busy`
  and the request's bounded ID without model dispatch. Each peer may hold at
  most 64 subscriptions (`rpc.subscriptions` on excess).
- **FD-backed output (D2).** Production engine, sandbox and proxy stdio run
  `serve(inputFd, outputFd, Tick)`. A joined writer thread owns a
  noninheritable output duplicate, and the single producer reserves one
  complete packet's worst-case byte size before dispatch so queued plus
  in-flight bytes (notifications and reply with newlines) never exceed 64 MiB.
  Packet ownership uses atomic SPSC publication and native wakes, freeing
  storage before returning capacity. During backpressure or drain, the serving
  thread waits on writer progress and `Tick` watches/deadlines without reading
  more stdin (Windows may keep one already-buffered 64 KiB read-ahead). POSIX
  requires exclusive descriptor use, sets nonblocking output and restores that
  flag after join, and blocks `SIGPIPE` on the writer thread (also setting and
  restoring `F_SETNOSIGPIPE` on macOS). Windows abort teardown retries
  `CancelSynchronousIo` across the entry race and retains handles until join.
  Normal EOF drains all replies while servicing `Tick` before joining (an
  unread open stdout delays completion without silently dropping replies).
  Counting serialization precedes wire allocation so oversized or over-deep
  replies become structured `mcp.response_too_large` errors retaining their
  bounded ID, charging both text and structured content once. The `istream` and
  `ostream` `serve` overloads stay synchronous for tests and embedding.
