// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// History commands: undo, redo and history.list (session-model §5).
#include "command_helpers.h"

namespace supple::engine {
namespace {

struct HistoryResult {
    std::int64_t version = 0;
    std::string label;
};

struct HistoryEntry {
    std::int64_t version = 0;
    std::string label, origin;
    std::uint64_t squashedSteps = 0;
};

struct HistoryList {
    std::vector<HistoryEntry> versions;
    bool canUndo = false, canRedo = false, truncated = false;
    std::uint64_t retainedBytes = 0, budgetBytes = 0;
};

void addHistoryStep(cmd::Registry& registry, bool undo) {
    Command<NoArgs, HistoryResult> c(undo ? "history.undo" : "history.redo", Kind::Action,
                                     undo ? cmd::Exposure::McpTool : cmd::Exposure::McpExec);
    c.summary =
        undo ? "Undo the last change on the current branch." : "Redo the last undone change.";
    c.description =
        undo ? "Steps the current branch back one version. The result is the version that is "
               "current afterwards and its label: the step before the one undone, not the "
               "undone step (history.list shows both)."
             : "Steps the current branch forward one version. The result is the version that "
               "is current afterwards and its label: the step that was redone.";
    c.tags = {"history"};
    c.result = schema::object<HistoryResult>("history_result")
                   .field("version", &HistoryResult::version)
                   .field("label", &HistoryResult::label)
                   .build();
    c.examples = {{undo ? "Undo" : "Redo", j("{}"), j(R"({"version": "<any>", "label": "<any>"})"),
                   undo ? "song" : "song_undone"}};
    c.run = [undo](const NoArgs&, Context& ctx) -> Result<HistoryResult> {
        EngineApp& app = engine::app(ctx);
        SUPPLE_TRY(undo ? app.history().undo() : app.history().redo());
        const model::Version* v =
            app.versions().version(app.versions().headVersion(app.versions().branch()));
        return HistoryResult{static_cast<std::int64_t>(v->id), v->txn.label};
    };
    addChecked(registry, std::move(c));
}

Result<HistoryList> historyList(const NoArgs&, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    HistoryList out;
    for (const model::Version* v : app.versions().history(20))
        out.versions.push_back(
            {static_cast<std::int64_t>(v->id), v->txn.label, v->txn.origin, v->squashedSteps});
    out.canUndo = app.versions().canUndo();
    out.canRedo = app.versions().canRedo();
    out.truncated = app.versions().historyTruncated();
    out.retainedBytes = app.versions().retainedBytes();
    out.budgetBytes = app.head().project->historyBudgetBytes;
    return out;
}

void addHistoryList(cmd::Registry& registry) {
    Command<NoArgs, HistoryList> c("history.list", Kind::Query);
    c.summary = "List the current branch's recent versions (newest first).";
    c.tags = {"history"};
    auto entry = schema::object<HistoryEntry>("history_entry")
                     .field("version", &HistoryEntry::version)
                     .field("label", &HistoryEntry::label)
                     .field("origin", &HistoryEntry::origin)
                     .field("squashed_steps", &HistoryEntry::squashedSteps)
                     .build();
    c.result = schema::object<HistoryList>("history_list")
                   .field("versions", &HistoryList::versions, schema::arrayOf(entry))
                   .field("can_undo", &HistoryList::canUndo)
                   .field("can_redo", &HistoryList::canRedo)
                   .field("truncated", &HistoryList::truncated)
                   .field("retained_bytes", &HistoryList::retainedBytes)
                   .field("budget_bytes", &HistoryList::budgetBytes)
                   .build();
    c.examples = {
        {"List", j("{}"),
         j(R"({"versions": "<any>", "can_undo": true, "can_redo": false, "truncated": false, "retained_bytes": "<any>", "budget_bytes": 1073741824})"),
         "song"}};
    c.run = historyList;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerHistoryCommands(cmd::Registry& registry) {
    addHistoryStep(registry, true);
    addHistoryStep(registry, false);
    addHistoryList(registry);
}

}  // namespace supple::engine
