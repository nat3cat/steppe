// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/base/result.h>
#include <supple/cmd/jobs.h>
#include <supple/json/json.h>
#include <supple/schema/schema.h>
#include <cassert>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace supple::cmd {

// Command results and events use fixed path and hint fields. RPC adds source
// locations. The CLI includes locations but omits empty path and hint fields.
enum class ErrorFormat { Command, Rpc, Cli };
json::Value encodeError(const Error&, ErrorFormat = ErrorFormat::Command);

enum class Kind : std::uint8_t { Query, Edit, Action };
enum class Exposure : std::uint8_t { McpTool, McpExec, Internal };
struct ErrorSpec {
    std::string code, when, hint;
};
struct Example {
    std::string title;
    json::Value args, result;
    std::string fixture;
};
struct Origin {
    enum class Type : std::uint8_t {
        Ui,
        Lua,
        Mcp,
        Rpc,
        Test,
        Internal,
        Agent
    } type = Type::Internal;
    std::string client, agent;
    // A continuous UI gesture (a fader drag): consecutive committed edits from
    // the same origin with the same non-empty gesture replace the head instead
    // of stacking — one undo step per gesture.
    std::string gesture = {};

    // The app's own window, or the part of it `client` names ("midi", "music").
    static Origin gui(std::string client = "gui", std::string gesture = {}) {
        return {Type::Ui, std::move(client), {}, std::move(gesture)};
    }
};
using Warning = schema::Warning;
// Adds a reply's warnings behind those it has: `warnings` of an object, {result, warnings} for
// any other value. None changes nothing.
void appendWarnings(json::Value& result, const std::vector<Warning>& warnings);

class Context;
// How a command that handed its work to a job is answered (Context::answerLater).
struct Later {
    std::string job;
    // The job's result, or its error, as if the command had done the work itself; or the job as
    // job.status shows it.
    enum class Answer { Result, Status } answer = Answer::Result;
    // The longest the caller waits. A job that still runs by then is answered with its status.
    double seconds = kAnswerSeconds;
    // The rest of the answer, on the model thread: called for a job that is done, and for every
    // Status. It may warn.
    std::function<void(json::Value& answer, Context&)> finish = {};
};

class Context {
  public:
    explicit Context(Origin origin = {}) : origin_(std::move(origin)) {}
    const Origin& origin() const { return origin_; }
    // Whether the caller can wait without this thread (Dispatcher::execute with an Answer). A
    // command with long work then starts a job for it and returns answerLater(), so that the
    // model thread, which is the window's, stays free. Never inside a transaction or for a
    // command that another one runs.
    bool canAnswerLater() const { return laterAllowed_ && !nested(); }
    // Whether another command runs this one with this context.
    bool nested() const { return depth_ > 1; }
    // What such a handler returns: not a failure, though it has an error's type so that a
    // handler with any result can return it.
    Error answerLater(Later later) {
        assert(canAnswerLater());
        later_ = std::move(later);
        return Error("command.later", "the job answers");
    }
    template <class S>
    void provide(S& service) {
        services_[std::type_index(typeid(S))] = {&service, !std::is_const_v<S>};
    }
    template <class S>
    bool has() const {
        return services_.contains(std::type_index(typeid(S)));
    }
    template <class S>
    S& service() const {
        auto it = services_.find(std::type_index(typeid(S)));
        assert(it != services_.end());
        assert(std::is_const_v<S> || it->second.mutableAccess);
        return *static_cast<S*>(const_cast<void*>(it->second.pointer));
    }
    // `reason`: a fixed word for the cause, for a code that names its causes.
    void warn(std::string code, std::string message, std::string path = {},
              std::string reason = {}) {
        warnings_.push_back(
            {std::move(code), std::move(message), std::move(path), std::move(reason)});
    }
    const std::vector<Warning>& warnings() const { return warnings_; }
    // The arguments a command's resolve step settled on: what the dispatcher logs and
    // history records for the command the caller ran. Only the outermost invocation owns
    // them: a command that runs another through the registry with this same context
    // (CommandInfo::invoke) leaves them as they were (InvocationScope).
    void setResolvedArgs(json::Value value) { resolvedArgs_ = std::move(value); }
    const std::optional<json::Value>& resolvedArgs() const { return resolvedArgs_; }
    std::optional<json::Value> takeResolvedArgs() { return std::move(resolvedArgs_); }

    // Marks one CommandInfo::invoke on this context. A nested one (inside another
    // command's run) puts the resolved arguments back as it found them on the way out, on
    // every path, so its own resolve step cannot replace the caller's.
    class InvocationScope {
      public:
        explicit InvocationScope(Context& context)
            : context_(context), nested_(context.depth_++ > 0) {
            if (nested_) outer_ = context.resolvedArgs_;
        }
        ~InvocationScope() {
            --context_.depth_;
            if (nested_) context_.resolvedArgs_ = std::move(outer_);
        }
        InvocationScope(const InvocationScope&) = delete;
        InvocationScope& operator=(const InvocationScope&) = delete;

      private:
        Context& context_;
        bool nested_;
        std::optional<json::Value> outer_;
    };

  private:
    friend class Dispatcher;
    Origin origin_;
    bool laterAllowed_ = false;
    std::optional<Later> later_;
    struct ServiceEntry {
        const void* pointer;
        bool mutableAccess;
    };
    std::unordered_map<std::type_index, ServiceEntry> services_;
    std::vector<Warning> warnings_;
    std::optional<json::Value> resolvedArgs_;
    unsigned depth_ = 0;  // CommandInfo::invoke calls in progress on this context
};
struct NoArgs {};
struct Empty {};

// Which of its arguments an edit only sets to what they say. Where that was so on a branch already,
// a merge leaves them out, since the other side may have changed it (docs/specs/session-model.md).
enum class Sets : std::uint8_t {
    Nothing,  // it does something, or adds something
    Values,   // each optional argument without a default, which leaves its value as it is if absent
    Together,  // all of them say one thing
};

// A typed handler and its registry entry share all descriptive fields.
struct CommandMetadata {
    CommandMetadata() = default;
    CommandMetadata(std::string commandName, Kind commandKind,
                    Exposure visibility = Exposure::McpExec)
        : name(std::move(commandName)), kind(commandKind), exposure(visibility) {}

    std::string name;
    int version = 1;
    Kind kind = Kind::Query;
    Exposure exposure = Exposure::McpExec;
    std::string summary, description;
    // Optional concise usage after the summary in tools/list. describe keeps the full text.
    std::string mcpHint;
    std::vector<std::string> tags;
    std::vector<ErrorSpec> errors;
    std::vector<Example> examples;
    Sets sets = Sets::Nothing;
    std::vector<std::string> details;  // of Sets::Values: arguments that only add to another one
};

// Common wire shapes have a canonical schema. A command can override it,
// for example to supply a narrower schema for its raw JSON result.
template <class T>
schema::Schema<T> commandSchema() {
    if constexpr (std::is_same_v<T, NoArgs> || std::is_same_v<T, Empty>) {
        static const auto shape =
            schema::object<T>(std::is_same_v<T, NoArgs> ? "no_args" : "empty").build();
        return shape;
    } else if constexpr (std::is_same_v<T, json::Value>) {
        return schema::any();
    } else {
        return {};
    }
}

template <class Args, class Res>
struct Command : CommandMetadata {
    using CommandMetadata::CommandMetadata;
    schema::Schema<Args> args = commandSchema<Args>();
    schema::Schema<Res> result = commandSchema<Res>();
    // Optional: settles what the caller left open (a random seed, "the selected") before `run`.
    // The log and the history record the arguments as it leaves them.
    std::function<Status(Args&, Context&)> resolve;
    std::function<Result<Res>(const Args&, Context&)> run;
};

struct CommandInfo : CommandMetadata {
    using CommandMetadata::CommandMetadata;
    CommandInfo() = default;
    json::Value argsSchema, resultSchema;
    std::vector<std::string_view> values() const;  // the arguments of Sets::Values
    Status validate(const json::Value&) const;
    Result<json::Value> invoke(const json::Value&, Context&) const;
    std::function<Status(const json::Value&)> validateResult;

  private:
    friend class Registry;
    friend class Dispatcher;
    explicit CommandInfo(CommandMetadata&& metadata) : CommandMetadata(std::move(metadata)) {}
    // Decode before entering the transaction. A prepared call borrows the
    // registered handler and input for this synchronous dispatch only.
    struct Prepared {
        std::vector<Warning> warnings;
        std::function<Result<json::Value>(Context&)> run;
        Result<json::Value> operator()(Context&) const;
    };
    std::function<Result<Prepared>(const json::Value&)> prepare;
};

class Registry {
  public:
    Registry();
    template <class Args, class Res>
    void add(Command<Args, Res> command) {
        assert(command.run);
        assert(command.exposure == Exposure::Internal || !command.examples.empty());
        CommandMetadata& metadata = command;
        CommandInfo info(std::move(metadata));
        auto args = std::move(command.args);
        auto result = std::move(command.result);
        info.argsSchema = args.jsonSchema();
        info.resultSchema = result.jsonSchema();
        info.validateResult = [result](const json::Value& value) { return result.validate(value); };
        info.prepare = [args, result, resolve = std::move(command.resolve),
                        run = std::move(command.run)](
                           const json::Value& value) -> Result<CommandInfo::Prepared> {
            CommandInfo::Prepared call;
            auto decoded = args.decode(value, {}, &call.warnings);
            if (!decoded) return std::move(decoded).error();
            call.run =
                [&, input = std::move(*decoded)](Context& context) mutable -> Result<json::Value> {
                if (resolve) {
                    SUPPLE_TRY(resolve(input, context));
                    context.setResolvedArgs(args.encode(input));
                }
                auto output = run(input, context);
                if (!output) return std::move(output).error();
                return result.encode(std::move(*output));
            };
            return call;
        };
        addInfo(std::move(info));
    }
    // The newest version when `version` is 0; null when there is none.
    const CommandInfo* find(std::string_view name, int version = 0) const;
    // The same, or an error that names the versions there are or the commands meant.
    Result<const CommandInfo*> lookup(std::string_view name, int version = 0) const;
    std::vector<const CommandInfo*> all() const;
    // The group of a command is the part of its name before the first '.' (the whole name for one
    // without a dot). describeGroup gives a group the one line the agent index shows for it, in
    // at most kMaxGroupSummary characters; a second line for a group replaces nothing and asserts.
    void describeGroup(std::string prefix, std::string summary);
    const std::map<std::string, std::string>& groups() const { return groups_; }
    // Every group that has a public (not Internal) command, by name: how many commands, and its
    // line (empty when none was declared; a test fails on that).
    struct GroupInfo {
        std::string name, summary;
        std::size_t commands = 0;
    };
    std::vector<GroupInfo> groupInfos() const;
    static constexpr std::size_t kMaxGroupSummary = 70;
    // The results of registry.groups and registry.list, computed here so that the commands and
    // the command line's `registry --groups` / `--group` give the same answer.
    // A group, kind or tag that does not exist is an error naming the valid ones; a search that
    // finds nothing is an empty list, with `groups` naming the groups whose line has the text.
    Result<json::Value> groupsResult(std::string_view group = {}) const;
    Result<json::Value> listResult(std::string_view tag, std::string_view kind,
                                   std::string_view text, std::string_view group) const;
    static std::string groupOf(std::string_view commandName);
    json::Value exportJson() const;

  private:
    void addInfo(CommandInfo info);
    // Registrations are immutable once published. Copies can add their own
    // entries without copying every schema, example and handler.
    std::map<std::pair<std::string, int>, std::shared_ptr<CommandInfo>> commands_;
    std::map<std::string, std::string> groups_;
};

struct Invocation {
    std::string command;
    json::Value args = json::Value::object();
    Origin origin;
};
struct LogRecord {
    std::uint64_t seq = 0, time_ms = 0;
    Origin origin;
    std::string command;
    int version = 1;
    json::Value args;
    bool ok = false;
    std::string errorCode, resultDigest;
    std::uint64_t duration_us = 0;
};

class Dispatcher;
class Host {
  public:
    virtual ~Host() = default;
    virtual Context makeContext(const Origin&) = 0;
    virtual Result<std::uint64_t> beginTransaction(const Origin&, std::string_view label) = 0;
    virtual Status commitTransaction(std::uint64_t) = 0;
    virtual Status rollbackTransaction(std::uint64_t) = 0;
    // Snapshot the open transaction before an invocation. On failure the
    // dispatcher calls the returned restore function, even if Lua catches it.
    // Capture failure refuses the invocation. Restore failure poisons the
    // outer transaction, even if the caller catches the command error.
    virtual Result<std::function<Status()>> invocationSavepoint() {
        return std::function<Status()>{};
    }
    virtual void log(LogRecord) = 0;
    virtual void emit(std::string_view topic, json::Value payload) = 0;
    // Called on the model thread when a top-level command has finished (its
    // transaction committed or rolled back, its job events flushed) and, in a
    // script, after each command the script ran. Hosts that mirror bus events
    // to in-process subscribers (Lua `q.on`) hand them over here, so a
    // subscriber sees an event after the command that emitted it.
    virtual void commandFinished() {}
    virtual bool actionTransactional(std::string_view) const { return false; }
    // Called after a command ran successfully inside the current transaction
    // (before it commits), with the resolved arguments — hosts that replay
    // history (branch merges) record edits here. Not called for queries or
    // for the batch command itself (its steps are reported one by one).
    virtual void invoked(std::string_view /*command*/, int /*version*/, const json::Value& /*args*/,
                         Kind /*kind*/) {}
    virtual std::uint64_t clockMs() const;
    // Called by ~Dispatcher while its JobManager is still alive: stop and join
    // any worker threads that report into it.
    virtual void stopJobs() {}
    // The dispatcher owns the job store; hosts may cancel their project work.
    virtual void dispatcherAttached(Dispatcher*) {}
    // Any producer thread, after publication and outside bus locks. Wake the
    // model thread only; execution remains in flushJobEvents().
    virtual void workQueued() {}
};

class Dispatcher {
  public:
    Dispatcher(const Registry& registry, Host& host);
    ~Dispatcher();
    Dispatcher(const Dispatcher&) = delete;
    Dispatcher& operator=(const Dispatcher&) = delete;
    Result<json::Value> execute(const Invocation& invocation);
    // The same for a caller that can wait without this thread: `answer` is called once, before
    // this returns or, for a command whose work a job does (Context::answerLater), from the
    // flushJobEvents() that sees the job ended or its time over. Never after the dispatcher.
    using Answer = std::function<void(Result<json::Value>)>;
    void execute(const Invocation& invocation, Answer answer);
    // The same for a caller that has nothing else to do on this thread: it waits here.
    Result<json::Value> executeWaiting(const Invocation& invocation);
    // When flushJobEvents() has to run for an answer whose time is over, if nothing wakes it
    // before; none while no caller waits.
    std::optional<std::chrono::steady_clock::time_point> nextAnswerDue() const;
    // Runs `body` inside one host transaction: every command `body` executes
    // through this dispatcher joins it (no nested transaction, and an Action
    // that is not transaction-safe is refused like a batch step), so the whole
    // body is one undo step and every invocation is recorded in order. An
    // error anywhere rolls the transaction back and passes through unchanged.
    // Called inside an open transaction it joins that one (the Lua `q.batch`
    // inside a script's own transaction).
    Result<json::Value> transact(std::string_view label, const Origin& origin,
                                 const std::function<Result<json::Value>()>& body);
    // Model-thread scoped admission, also applies to nested Lua/batch calls.
    using Admission = std::function<Status(const Invocation&)>;
    Result<json::Value> guarded(Admission admission,
                                const std::function<Result<json::Value>()>& body);
    const Registry& registry() const { return registry_; }
    JobManager& jobs() { return jobs_; }
    // Model-thread follow-up work (thread-safe to call): runs at the next
    // flushJobEvents(), i.e. right after the command that is executing, or on
    // the next loop tick when posted from a job's worker. A failure is emitted
    // as `bus.post_failed` {label, error, message}. Commands reach the dispatcher with
    // ctx.service<cmd::Dispatcher>().
    // `Edit` work changes the project on the caller's behalf (adding renders):
    // while a transact() transaction is open (a batch or script waiting in
    // job.wait) it stays queued and runs after that transaction closes, so it
    // never joins an unrelated undo step or rollback. `Service` work (job
    // completion) runs at any flush, so job.wait can see the job finish.
    enum class PostKind { Service, Edit };
    void post(std::string label, std::function<Status()> work, PostKind kind = PostKind::Service);
    // Runs posted work, then emits pending job events. Call it from the loop's
    // tick too: job events and follow-ups from workers wait for it.
    void flushJobEvents();
    // For what shows a job: what the command that began it had left to add to the result
    // (Later::finish), when it was answered before the job ended. Audio that it asked for comes
    // into `status` itself as `inline_audio`, where no job's own result can put any.
    void finishResult(json::Value& status, Context& notes) const;

  private:
    // A caller of execute() whose command a job works for.
    struct Waiting {
        Later later;
        std::vector<Warning> warnings;  // the command's own
        std::chrono::steady_clock::time_point until;
        Answer answer;
    };
    // Logs what run() did. A command that answers later fills in `waiting`, which is null for a
    // caller that can't wait.
    Result<json::Value> dispatch(const Invocation&, std::optional<Waiting>* waiting = nullptr);
    // Fills in the record's command, version and arguments as it settles them.
    Result<json::Value> run(const Invocation&, LogRecord&, std::optional<Waiting>* waiting);
    // Answers the callers whose job ended or whose time is over.
    void answerWaiting();
    Result<json::Value> laterAnswer(Waiting&, std::optional<JobManager::Outcome>);
    static Result<json::Value> handlerResult(const CommandInfo&, const CommandInfo::Prepared&,
                                             Context&);
    Result<json::Value> batch(const json::Value& args, const Origin&);
    const Registry& registry_;
    Host& host_;
    JobManager jobs_;
    std::uint64_t sequence_ = 0;
    std::vector<Admission> admissions_;
    std::vector<Waiting> waiting_;
    // By job: of callers whose time was over before it ended.
    std::map<std::string, decltype(Later::finish), std::less<>> unfinished_;
    int transactionDepth_ = 0;  // > 0: commands join the open transact() transaction
    std::optional<Error> transactionFailure_;
    std::mutex postedMutex_;
    struct Posted {
        std::string label;
        std::function<Status()> work;
        PostKind kind;
    };
    std::vector<Posted> posted_;
};

}  // namespace supple::cmd
