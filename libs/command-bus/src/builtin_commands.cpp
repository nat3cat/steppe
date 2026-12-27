// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The commands of the bus itself: registry.*, job.* and batch.
#include <algorithm>
#include <chrono>
#include "bus_detail.h"

namespace supple::cmd {
namespace {
struct ListArgs {
    std::optional<std::string> tag, kind, text, group;
};
struct DescribeArgs {
    std::string command;
};
struct GroupsArgs {
    std::optional<std::string> group;
};
struct JobArgs {
    std::string job;
};
struct WaitArgs {
    std::string job;
    std::optional<double> timeout;
};

template <class Args>
Command<Args, json::Value> builtin(std::string name, Kind kind, std::string summary,
                                   Example example) {
    Command<Args, json::Value> c(std::move(name), kind);
    c.summary = c.description = std::move(summary);
    c.result = schema::anyObject();
    c.examples.push_back(std::move(example));
    return c;
}

Result<json::Value> registryDescribe(const DescribeArgs& args, Context& ctx) {
    const auto named = detail::parseCommandName(args.command);
    if (!named) return named.error();
    const auto info = ctx.service<const Registry>().lookup(named->name, named->version);
    if (!info) return info.error();
    return detail::commandJson(**info);
}

void addRegistryCommands(Registry& registry) {
    auto listed = json::Value::object({{"name", "registry.list"},
                                       {"version", 1},
                                       {"kind", "query"},
                                       {"summary", "List available commands."},
                                       {"exposure", "mcp-exec"}});
    auto list = builtin<ListArgs>(
        "registry.list", Kind::Query, "List available commands.",
        {"List commands", json::Value::object({{"text", "registry.list"}}),
         json::Value::object({{"commands", json::Array{std::move(listed)}}}), "empty"});
    list.args = schema::object<ListArgs>("registry_list_args")
                    .field("tag", &ListArgs::tag)
                    .field("kind", &ListArgs::kind)
                    .field("text", &ListArgs::text)
                    .field("group", &ListArgs::group)
                    .build();
    list.run = [](const ListArgs& a, Context& ctx) {
        return ctx.service<const Registry>().listResult(a.tag.value_or(""), a.kind.value_or(""),
                                                        a.text.value_or(""), a.group.value_or(""));
    };
    registry.add(std::move(list));

    auto describe = builtin<DescribeArgs>(
        "registry.describe", Kind::Query, "Describe a command.",
        {"Describe registry.list", json::Value::object({{"command", "registry.list"}}),
         detail::commandJson(*registry.find("registry.list")), "empty"});
    describe.args = schema::object<DescribeArgs>("registry_describe_args")
                        .field("command", &DescribeArgs::command)
                        .build();
    describe.run = registryDescribe;
    registry.add(std::move(describe));

    const std::string line = "The command registry: list, describe and group the commands.";
    registry.describeGroup("registry", line);
    auto own = json::Value::object({{"name", "registry"}, {"count", 3}, {"summary", line}});
    auto groups = builtin<GroupsArgs>(
        "registry.groups", Kind::Query, "List the command groups, with one line each.",
        {"List one group", json::Value::object({{"group", "registry"}}),
         json::Value::object({{"groups", json::Array{std::move(own)}}}), "empty"});
    groups.args = schema::object<GroupsArgs>("registry_groups_args")
                      .field("group", &GroupsArgs::group)
                      .build();
    groups.run = [](const GroupsArgs& a, Context& ctx) {
        return ctx.service<const Registry>().groupsResult(a.group.value_or(""));
    };
    registry.add(std::move(groups));
}

Result<json::Value> jobStatus(const JobArgs& args, Context& ctx) {
    auto status = ctx.service<JobManager>().status(args.job);
    if (status) ctx.service<Dispatcher>().finishResult(*status, ctx);
    return status;
}

Result<json::Value> jobWait(const WaitArgs& args, Context& ctx) {
    using Clock = std::chrono::steady_clock;
    const double requested = args.timeout.value_or(kMaxWaitSeconds);
    const double allowed = std::min(requested, kMaxWaitSeconds);
    const auto finish = [clamped = requested > allowed](json::Value& status, Context&) {
        if (clamped) status["timeout_clamped_s"] = kMaxWaitSeconds;
    };
    auto& jobs = ctx.service<JobManager>();
    if (ctx.canAnswerLater()) {
        if (auto known = jobs.status(args.job); !known) return known;
        return ctx.answerLater({args.job, Later::Answer::Status, allowed, finish});
    }
    const auto until = Clock::now() + std::chrono::duration_cast<Clock::duration>(
                                          std::chrono::duration<double>(allowed));
    for (;;) {
        // A worker's result can need work on this thread before the job is done (importing the
        // file it wrote), so what workers posted runs here while the caller waits.
        ctx.service<Dispatcher>().flushJobEvents();
        auto status = jobs.status(args.job);
        if (!status) return status;
        const double left = std::chrono::duration<double>(until - Clock::now()).count();
        if (*status->find("status") != "running" || left <= 0) {
            ctx.service<Dispatcher>().finishResult(*status, ctx);
            finish(*status, ctx);
            return status;
        }
        if (auto waited = jobs.wait(args.job, std::min(detail::kWaitSlice, left)); !waited)
            return waited;
    }
}

Result<json::Value> jobCancel(const JobArgs& args, Context& ctx) {
    auto& jobs = ctx.service<JobManager>();
    SUPPLE_TRY(jobs.cancel(args.job));
    return jobs.status(args.job);
}

// An example on the running job "jb_1".
Example jobExample(std::string title, const char* status,
                   json::Value args = json::Value::object()) {
    args["job"] = "jb_1";
    auto progress = json::Value::object({{"fraction", 0.0}, {"message", ""}});
    return {std::move(title), std::move(args),
            json::Value::object(
                {{"job", "jb_1"}, {"status", status}, {"progress", std::move(progress)}}),
            "job_running"};
}

void addJobCommands(Registry& registry) {
    registry.describeGroup("job", "Background jobs: status, wait and cancel.");
    const auto jobArgs = schema::object<JobArgs>("job_args").field("job", &JobArgs::job).build();

    auto status = builtin<JobArgs>("job.status", Kind::Query, "Get a job's status.",
                                   jobExample("Get job", "running"));
    status.args = jobArgs;
    status.run = jobStatus;
    registry.add(std::move(status));

    auto get = builtin<JobArgs>("job.get", Kind::Query, "Get a job's status and progress.",
                                jobExample("Get render job", "running"));
    get.args = jobArgs;
    get.run = jobStatus;
    registry.add(std::move(get));

    auto wait = builtin<WaitArgs>(
        "job.wait", Kind::Query, "Wait for a job.",
        jobExample("Wait for job", "running", json::Value::object({{"timeout_s", 0}})));
    wait.description =
        "Wait for a job. Answers when the job finishes, after timeout_s seconds (default 30) at "
        "the "
        "latest; "
        "a larger timeout_s is accepted and clamped to 30, and the result then carries "
        "\"timeout_clamped_s\": 30. Otherwise the result is what job.status returns.";
    wait.args = schema::object<WaitArgs>("job_wait_args")
                    .field("job", &WaitArgs::job)
                    .field("timeout_s", &WaitArgs::timeout,
                           schema::number().min(0).doc(
                               "Seconds to wait (default 30). A larger value is clamped to 30 and "
                               "reported as timeout_clamped_s."))
                    .build();
    wait.run = jobWait;
    registry.add(std::move(wait));

    auto cancel = builtin<JobArgs>("job.cancel", Kind::Action, "Cancel a job.",
                                   jobExample("Cancel job", "cancelled"));
    cancel.args = jobArgs;
    cancel.run = jobCancel;
    registry.add(std::move(cancel));

    auto list = builtin<NoArgs>("job.list", Kind::Query, "List session jobs.",
                                {"List jobs", json::Value::object(),
                                 json::Value::object({{"jobs", json::Value::array()}}), "empty"});
    list.run = [](const NoArgs&, Context& ctx) -> Result<json::Value> {
        return ctx.service<JobManager>().list();
    };
    registry.add(std::move(list));
}

void addBatch(Registry& registry) {
    registry.describeGroup("batch", "Run several commands atomically (in the DAW, one undo step).");
    auto batch = builtin<detail::BatchArgs>(
        "batch", Kind::Edit, "Run commands atomically.",
        {"Empty batch", json::Value::object({{"steps", json::Value::array()}}),
         json::Value::object({{"label", ""}, {"results", json::Value::array()}}), "empty"});
    batch.exposure = Exposure::McpTool;
    batch.args = detail::batchArgsSchema();
    // The dispatcher runs it: a step is a dispatch of its own, inside the batch's transaction.
    batch.run = [](const detail::BatchArgs&, Context&) -> Result<json::Value> {
        return Error("command.internal", "batch must run through Dispatcher");
    };
    registry.add(std::move(batch));
}
}  // namespace

const schema::Schema<detail::BatchArgs>& detail::batchArgsSchema() {
    static const auto schema = [] {
        const auto step = schema::object<BatchStep>("batch_step")
                              .field("command", &BatchStep::command)
                              .field("args", &BatchStep::args, schema::anyObject())
                              .field("as", &BatchStep::as)
                              .build();
        return schema::object<BatchArgs>("batch_args")
            .field("label", &BatchArgs::label)
            .field("steps", &BatchArgs::steps, schema::arrayOf(step).maxItems(256))
            .build();
    }();
    return schema;
}

void detail::addBuiltinCommands(Registry& registry) {
    addRegistryCommands(registry);
    addBatch(registry);
    addJobCommands(registry);
}
}  // namespace supple::cmd
