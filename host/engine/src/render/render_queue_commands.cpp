// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// render.queue.*: renders kept for later, each pinned to what it was queued at.
#include <algorithm>

#include "commands/command_helpers.h"
#include "render/render_commands.h"
#include "render/render_plan.h"
#include "render/render_run.h"

namespace supple::engine {
namespace {

struct QueueAddArgs {
    std::string command;
    json::Value args = json::Value::object();
    std::optional<std::string> label;
};
struct QueueRemoveArgs {
    std::optional<std::string> id;
    bool all = false;
};
struct QueueRunArgs {
    bool job = false;
};

json::Value queueEntry(const QueuedRender& q) {
    return json::Value::object({{"id", q.id},
                                {"command", q.command},
                                {"label", q.label},
                                {"version", static_cast<std::int64_t>(q.version)},
                                {"files", q.files},
                                {"args", q.args}});
}

Error queueArgsError(Error error) {
    auto prefix = [](auto&& self, Error& e) -> void {
        e.path = "/args/args" + e.path;
        for (auto& detail : e.details) self(self, detail);
    };
    prefix(prefix, error);
    return error;
}

// The arguments that render the same later: the version the plan read (a
// branch's head, or a capture's own), the settings as they resolved, and the
// loop as beats.
RenderArgs pinnedArgs(EngineApp& app, const RenderArgs& args, const RenderPlan& planned) {
    RenderArgs pinned;
    pinned.sel.version = static_cast<std::int64_t>(planned.version);
    pinned.sel.master = args.sel.master;
    pinned.sel.name = args.sel.name;
    pinned.sel.regions = args.sel.regions;
    pinned.sel.analyze = args.sel.analyze;
    pinned.settings = planned.settings;
    // What nothing gave has no value to keep: a default saved later could give one.
    if (!pinned.settings.limitTruePeakDb) pinned.settings.limitTruePeakDb.emplace();
    if (!pinned.settings.metadata) pinned.settings.metadata.emplace();
    if (planned.performance) {
        // The object it resolved to, never "captured" or "launcher",
        // so a queued render does not grow; its range is its own.
        pinned.sel.performance = capturedPerformanceSchema().encode(planned.performance->perf);
        pinned.settings.bounds.reset();
        pinned.settings.startBeat.reset();
        pinned.settings.endBeat.reset();
    } else if (pinned.settings.bounds == rs::Bounds::Loop) {
        const auto& session = planned.tasks.empty() ? app.view() : planned.tasks[0].session;
        pinned.settings.bounds = rs::Bounds::Custom;
        pinned.settings.startBeat = session.timeMap->beatAt(app.transport().loop().start);
        pinned.settings.endBeat = session.timeMap->beatAt(app.transport().loop().end);
    }
    return pinned;
}

Result<json::Value> renderQueueAdd(const QueueAddArgs& a, Context& ctx) {
    auto& app = engine::app(ctx);
    auto decoded = renderArgsSchema().decode(a.args);
    if (!decoded) return queueArgsError(std::move(decoded).error());
    RenderArgs args = std::move(*decoded);
    args.sel.job = false;
    auto input = renderInput(app, a.command, args);
    if (!input) return queueArgsError(std::move(input).error());
    auto planned = planRender(app, *input, true);
    if (!planned) return queueArgsError(std::move(planned).error());
    QueuedRender q;
    q.id = app.renders().nextQueueId();
    q.command = a.command;
    q.version = planned->version;
    q.branch = planned->branch;
    q.pin = app.versions().pin(q.version);
    q.args = renderArgsSchema().encode(pinnedArgs(app, args, *planned));
    q.files = json::Value::array();
    for (const auto& task : planned->tasks) q.files.push_back(task.outputs.front().path.string());
    const std::string what = a.command.substr(std::string_view("render.").size());
    const auto n = planned->tasks.size();
    q.label = a.label.value_or(what + " @ v" + std::to_string(q.version) + " (" +
                               std::to_string(n) + (n == 1 ? " file)" : " files)"));
    json::Value out = queueEntry(q);
    app.renders().queue().push_back(std::move(q));
    return out;
}

void addRenderQueueAdd(cmd::Registry& registry) {
    Command<QueueAddArgs, json::Value> c("render.queue.add", Kind::Action);
    c.summary = "Queue a render (mix, stems, regions) for render.queue.run.";
    c.description =
        "args: the render command's arguments (as for render.mix/stems/regions). The queued "
        "render is pinned to the session and settings as they are now (its version, a "
        "branch's head when branch is given, and the effective render settings, a loop "
        "range as beats), so later edits do not change it; a dry run lists its files now. "
        "A performance is stored as the captured_performance it resolved to. "
        "The queue is transport-like state: not an undo step, not saved with the project.";
    c.tags = {"render"};
    c.args = schema::object<QueueAddArgs>("render_queue_add_args")
                 .field("command", &QueueAddArgs::command,
                        schema::string().pattern("^render\\.(mix|stems|regions)$",
                                                 "render.mix, render.stems or render.regions"))
                 .field("args", &QueueAddArgs::args)
                 .field("label", &QueueAddArgs::label)
                 .build();
    c.errors = renderErrors("render.dry-run");  // it plans the render now
    c.examples = {{"Queue the mix as it is now",
                   j(R"({"command":"render.mix","args":{"end_beat":1,"name":"queued"}})"),
                   j(R"({"id":"q1","command":"render.mix","label":"<any>","version":"<any>",
                           "files":"<any>","args":"<any>"})"),
                   "song"}};
    c.run = renderQueueAdd;
    registry.add(std::move(c));
}

void addRenderQueueList(cmd::Registry& registry) {
    Command<cmd::NoArgs, json::Value> c("render.queue.list", Kind::Query);
    c.summary = "The queued renders, in the order render.queue.run runs them.";
    c.tags = {"render"};
    c.examples = {{"Empty", j("{}"), j(R"({"queue":[]})"), "empty"}};
    c.run = [](const cmd::NoArgs&, Context& ctx) -> Result<json::Value> {
        json::Value list = json::Value::array();
        for (const auto& q : engine::app(ctx).renders().queue()) list.push_back(queueEntry(q));
        return json::Value::object({{"queue", std::move(list)}});
    };
    registry.add(std::move(c));
}

Result<json::Value> renderQueueRemove(const QueueRemoveArgs& a, Context& ctx) {
    auto& queue = engine::app(ctx).renders().queue();
    json::Value out = json::Value::object();
    if (a.all) {
        out["removed"] = static_cast<std::int64_t>(queue.size());
        queue.clear();
        return out;
    }
    if (!a.id)
        return Error("render.queue_unknown", "give id or all", "/id",
                     "render.queue.list shows the ids");
    const auto before = queue.size();
    std::erase_if(queue, [&](const auto& q) { return q.id == *a.id; });
    if (queue.size() == before)
        return Error("render.queue_unknown", "no queued render " + *a.id, "/id",
                     "render.queue.list shows the ids");
    out["removed"] = 1;
    return out;
}

void addRenderQueueRemove(cmd::Registry& registry) {
    Command<QueueRemoveArgs, json::Value> c("render.queue.remove", Kind::Action);
    c.summary = "Take a render off the queue (id), or clear it (all: true).";
    c.tags = {"render"};
    c.args = schema::object<QueueRemoveArgs>("render_queue_remove_args")
                 .field("id", &QueueRemoveArgs::id)
                 .field("all", &QueueRemoveArgs::all)
                 .defaultValue(false)
                 .build();
    c.errors = {
        {"render.queue_unknown", "no queued render with that id", "render.queue.list shows them"}};
    c.examples = {{"Clear", j(R"({"all":true})"), j(R"({"removed":0})"), "empty"}};
    c.run = renderQueueRemove;
    registry.add(std::move(c));
}

Result<json::Value> renderQueueRun(const QueueRunArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    if (app.renders().queue().empty())
        return Error("render.queue_empty", "the render queue is empty", {},
                     "render.queue.add a render first");
    struct Queued {
        std::string id, label;
    };
    std::vector<Queued> queued;
    std::vector<RenderPlan> plans;  // all planned before any renders
    for (const auto& q : app.renders().queue()) {
        auto args = renderArgsSchema().decode(q.args);
        if (!args) return std::move(args).error();
        auto input = renderInput(app, q.command, *args);
        if (!input) return std::move(input).error();
        input->branch = q.branch;
        auto plan = planRender(app, *input);
        if (!plan) return std::move(plan).error();
        plans.push_back(std::move(*plan));
        queued.push_back({q.id, q.label});
    }
    const auto entry = [](const Queued& q, const json::Value& result) {
        auto out = json::Value::object(
            {{"id", q.id}, {"label", q.label}, {"files", *result.find("files")}});
        if (const auto* skipped = result.find("skipped")) out["skipped"] = *skipped;
        return out;
    };
    const auto leave = [&app](const std::string& id) {
        std::erase_if(app.renders().queue(), [&](const auto& q) { return q.id == id; });
    };
    if (a.job) {
        RenderJob job;
        job.plans = std::move(plans);
        job.result = [queued, entry](const std::vector<json::Value>& results) {
            json::Value renders = json::Value::array();
            for (std::size_t i = 0; i < results.size(); ++i)
                renders.push_back(entry(queued[i], results[i]));
            return json::Value::object({{"renders", std::move(renders)}});
        };
        job.finished = [queued, leave](std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) leave(queued[i].id);
        };
        auto id = startRenderJob(ctx, std::move(job));
        if (!id) return std::move(id).error();
        return json::Value::object({{"job", *id}, {"status", "running"}});
    }
    json::Value renders = json::Value::array();
    for (std::size_t i = 0; i < plans.size(); ++i) {
        auto result = renderNow(ctx, plans[i]);
        if (!result) return std::move(result).error();
        leave(queued[i].id);
        renders.push_back(entry(queued[i], *result));
    }
    return json::Value::object({{"renders", std::move(renders)}});
}

void addRenderQueueRun(cmd::Registry& registry) {
    Command<QueueRunArgs, json::Value> c("render.queue.run", Kind::Action);
    c.summary = "Run every queued render in order, removing each when done.";
    c.description =
        "Each render renders the version it was queued at. job: true runs them as one job "
        "(job.get for progress). The result lists each render's files under its id.";
    c.tags = {"render"};
    c.args = schema::object<QueueRunArgs>("render_queue_run_args")
                 .field("job", &QueueRunArgs::job)
                 .defaultValue(false)
                 .build();
    c.errors = renderErrors("render.mix");  // each queued render, planned and run
    c.errors.insert(c.errors.begin(),
                    {"render.queue_empty", "nothing is queued", "render.queue.add first"});
    c.examples = {{"Render the queue", j("{}"), j(R"({"renders":"<any>"})"), "render_queued"}};
    c.run = renderQueueRun;
    registry.add(std::move(c));
}
}  // namespace

void registerRenderQueueCommands(cmd::Registry& registry) {
    addRenderQueueAdd(registry);
    addRenderQueueList(registry);
    addRenderQueueRemove(registry);
    addRenderQueueRun(registry);
}
}  // namespace supple::engine
