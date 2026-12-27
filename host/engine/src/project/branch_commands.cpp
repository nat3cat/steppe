// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// branch.create, switch, list, diff, merge and delete (docs/specs/session-model.md#branches).
#include "commands/command_helpers.h"

namespace supple::engine {
namespace {

struct BranchCreateArgs {
    std::string name;
    std::optional<std::string> from;
    std::optional<std::int64_t> version;
    bool switchTo = true;
};
struct BranchName {
    std::string name;
};
struct BranchList {
    std::vector<std::string> branches;
    std::string current;
};
struct BranchDiffArgs {
    std::string a, b;
};
struct DiffEntry {
    std::string op, id;
    std::vector<std::string> fields;
};
struct BranchDiff {
    std::vector<DiffEntry> changes;
};
struct BranchMergeArgs {
    std::string from;
    std::optional<std::string> into;
};
struct BranchMergeResult {
    bool fastForward = false, upToDate = false;
    std::int64_t version = 0;
    json::Value remapped;
    std::optional<json::Value> renumbered;
};

auto branchName() {
    return schema::string().pattern("^[A-Za-z0-9][A-Za-z0-9._/-]{0,99}$",
                                    "a branch name like agent/claude/darker");
}
schema::Schema<BranchName> nameArgs() {
    return schema::object<BranchName>("branch_name")
        .field("name", &BranchName::name, branchName())
        .build();
}
schema::Schema<BranchName> nameResult() {
    return schema::object<BranchName>("branch_name").field("name", &BranchName::name).build();
}

Result<BranchName> branchCreate(const BranchCreateArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    if (a.version) {
        if (a.from)
            return Error("branch.args", "give from or version, not both", "/version",
                         "version starts the branch at a version of the current branch");
        SUPPLE_TRY(
            app.history().store().createBranchAt(a.name, static_cast<std::uint64_t>(*a.version)));
    } else
        SUPPLE_TRY(
            app.history().store().createBranch(a.name, a.from.value_or(app.versions().branch())));
    if (a.switchTo) SUPPLE_TRY(app.history().switchBranch(a.name));
    return BranchName{a.name};
}

void addBranchCreate(cmd::Registry& registry) {
    Command<BranchCreateArgs, BranchName> c("branch.create", Kind::Action, cmd::Exposure::McpTool);
    c.summary = "Start a branch from a head or an earlier version and switch to it.";
    c.description =
        "Agents: work on agent/<you>/<topic> branches, then branch.diff and branch.merge into "
        "main. "
        "Merging replays your edits onto main even if main moved; conflicting edits are "
        "reported.";
    c.tags = {"branch"};
    c.args = schema::object<BranchCreateArgs>("branch_create_args")
                 .field("name", &BranchCreateArgs::name, branchName())
                 .field("from", &BranchCreateArgs::from, branchName())
                 .field("version", &BranchCreateArgs::version,
                        schema::integer().min(1).doc(
                            "Start at this version of the current branch's history "
                            "(history.list; a render result's version) instead of a head"))
                 .field("switch", &BranchCreateArgs::switchTo)
                 .defaultValue(true)
                 .build();
    c.result = nameResult();
    c.errors = {
        {"branch.exists", "a branch with that name exists", "pick another name or switch to it"}};
    c.examples = {{"An agent branch", j(R"({"name": "agent/claude/darker"})"),
                   j(R"({"name": "agent/claude/darker"})"), "song"}};
    c.run = branchCreate;
    addChecked(registry, std::move(c));
}

void addBranchSwitch(cmd::Registry& registry) {
    Command<BranchName, BranchName> c("branch.switch", Kind::Action, cmd::Exposure::McpTool);
    c.summary = "Make another branch current (edits, undo and playback follow it).";
    c.tags = {"branch"};
    c.args = nameArgs();
    c.result = nameResult();
    c.examples = {{"Back to main", j(R"({"name": "main"})"), j(R"({"name": "main"})"), "song"}};
    c.run = [](const BranchName& a, Context& ctx) -> Result<BranchName> {
        SUPPLE_TRY(app(ctx).history().switchBranch(a.name));
        return BranchName{a.name};
    };
    addChecked(registry, std::move(c));
}

void addBranchList(cmd::Registry& registry) {
    Command<NoArgs, BranchList> c("branch.list", Kind::Query);
    c.summary = "List branches and the current one.";
    c.tags = {"branch"};
    c.result = schema::object<BranchList>("branch_list")
                   .field("branches", &BranchList::branches)
                   .field("current", &BranchList::current)
                   .build();
    c.examples = {{"List", j("{}"), j(R"({"branches": ["main"], "current": "main"})"), "empty"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<BranchList> {
        EngineApp& app = engine::app(ctx);
        return BranchList{app.versions().branches(), app.versions().branch()};
    };
    addChecked(registry, std::move(c));
}

Result<BranchDiff> branchDiff(const BranchDiffArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    auto ha = app.versions().head(a.a), hb = app.versions().head(a.b);
    if (!ha) return Error("branch.unknown", "no branch " + a.a, "/a", "see branch.list");
    if (!hb) return Error("branch.unknown", "no branch " + a.b, "/b", "see branch.list");
    BranchDiff out;
    static constexpr const char* kOps[] = {"add", "remove", "update"};
    for (auto& d : model::diff(*ha, *hb))
        out.changes.push_back({kOps[static_cast<int>(d.op)], d.id.str(), std::move(d.fields)});
    return out;
}

void addBranchDiff(cmd::Registry& registry) {
    Command<BranchDiffArgs, BranchDiff> c("branch.diff", Kind::Query, cmd::Exposure::McpTool);
    c.summary = "What differs between two branch heads: added, removed, changed objects.";
    c.tags = {"branch"};
    c.args = schema::object<BranchDiffArgs>("branch_diff_args")
                 .field("a", &BranchDiffArgs::a, branchName())
                 .field("b", &BranchDiffArgs::b, branchName())
                 .build();
    auto entry = schema::object<DiffEntry>("diff_entry")
                     .field("op", &DiffEntry::op)
                     .field("id", &DiffEntry::id)
                     .field("fields", &DiffEntry::fields)
                     .build();
    c.result = schema::object<BranchDiff>("branch_diff")
                   .field("changes", &BranchDiff::changes, schema::arrayOf(entry))
                   .build();
    c.examples = {{"Main against itself", j(R"({"a": "main", "b": "main"})"),
                   j(R"({"changes": []})"), "song"}};
    c.run = branchDiff;
    addChecked(registry, std::move(c));
}

Result<BranchMergeResult> branchMerge(const BranchMergeArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const std::string into = a.into.value_or("main");
    auto out = app.history().merge(ctx.service<const cmd::Registry>(), a.from, into);
    if (!out.conflicts.empty()) {
        Error e("branch.conflict", std::to_string(out.conflicts.size()) + " conflict(s) merging " +
                                       a.from + " into " + into + "; nothing was merged");
        e.hint = "change one side (or undo the edit on the branch) and merge again";
        for (const auto& cf : out.conflicts)
            e.details.emplace_back(cf.kind == model::Conflict::Kind::ConcurrentEdit
                                       ? "merge.concurrent_edit"
                                       : "merge.invalid",
                                   cf.message, "/steps/" + std::to_string(cf.step),
                                   cf.object ? "object " + cf.object->str() : "");
        return e;
    }
    BranchMergeResult r;
    r.fastForward = out.fastForward;
    r.upToDate = out.upToDate;
    r.version = static_cast<std::int64_t>(out.head);
    r.remapped = json::Value::object();
    for (const auto& [from, to] : out.remap) r.remapped[from.str()] = to.str();
    if (!out.renumbered.empty()) r.renumbered = json::Value::object();
    for (const auto& [before, now] : out.renumbered) (*r.renumbered)[before.str()] = now.str();
    return r;
}

void addBranchMerge(cmd::Registry& registry) {
    Command<BranchMergeArgs, BranchMergeResult> c("branch.merge", Kind::Action,
                                                  cmd::Exposure::McpTool);
    c.summary = "Merge a branch into another (default: main) by replaying its edits.";
    c.description =
        "Fast-forwards when the target has nothing the branch lacks. Otherwise replays the edits "
        "the target lacks; IDs may change (see remapped, renumbered). Works both ways, any number "
        "of times. If both sides changed a field of an object, or one removed what the other "
        "changed or added to, nothing is merged; the error lists each conflict.";
    c.tags = {"branch"};
    c.args = schema::object<BranchMergeArgs>("branch_merge_args")
                 .field("from", &BranchMergeArgs::from, branchName())
                 .field("into", &BranchMergeArgs::into, branchName())
                 .build();
    c.result =
        schema::object<BranchMergeResult>("branch_merge")
            .field("fast_forward", &BranchMergeResult::fastForward)
            .field("up_to_date", &BranchMergeResult::upToDate)
            .field("version", &BranchMergeResult::version)
            .field("remapped", &BranchMergeResult::remapped,
                   schema::any().doc("Objects of the branch: their ID there -> in the target"))
            .field("renumbered", &BranchMergeResult::renumbered,
                   schema::any().doc("The target's own objects that have another ID now: "
                                     "before -> now. Absent when none has"))
            .build();
    c.errors = {{"branch.conflict", "both sides changed the same thing",
                 "details: one per conflict with the object"}};
    c.examples = {
        {"Merge an agent branch", j(R"({"from": "agent/claude/darker"})"),
         j(R"({"fast_forward": true, "up_to_date": false, "version": "<any>", "remapped": {}})"),
         "branch_ahead"}};
    c.run = branchMerge;
    addChecked(registry, std::move(c));
}

void addBranchDelete(cmd::Registry& registry) {
    Command<BranchName, Empty> c("branch.delete", Kind::Action);
    c.summary = "Delete a branch (not main, not the current one).";
    c.tags = {"branch"};
    c.args = nameArgs();
    c.examples = {{"Delete", j(R"({"name": "agent/claude/darker"})"), j("{}"), "branch_ahead"}};
    c.run = [](const BranchName& a, Context& ctx) -> Result<Empty> {
        SUPPLE_TRY(app(ctx).history().store().deleteBranch(a.name));
        return Empty{};
    };
    addChecked(registry, std::move(c));
}

}  // namespace

void registerBranchCommands(cmd::Registry& registry) {
    addBranchCreate(registry);
    addBranchSwitch(registry);
    addBranchList(registry);
    addBranchDiff(registry);
    addBranchMerge(registry);
    addBranchDelete(registry);
}

}  // namespace supple::engine
