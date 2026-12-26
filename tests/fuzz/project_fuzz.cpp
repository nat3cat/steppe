// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/engine/app.h>
#include <supple/engine/edit_history.h>
#include <supple/json/json.h>
#include <supple/model/project_file.h>
#include <supple/model/schemas.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace {

namespace model = supple::model;

// The rule project.open applies to every saved step.
supple::Status replayable(const model::Invocation& step) {
    return supple::engine::EditHistory::replayable(supple::engine::engineCommands(), step);
}

// A saved project without its branches' id counters. Opening may raise those: a version that a
// branch shares with main's head carries main's.
std::string withoutCounters(const std::string& text) {
    auto doc = supple::json::parse(text);
    if (!doc) __builtin_trap();
    if (doc->find("branches"))
        for (auto& ref : (*doc)["branches"]["refs"].asObject())
            ref.value.asObject().erase("next_ids");
    return supple::json::writeCanonical(*doc);
}

// Saving what was opened from `text` gives `text` again, or does from the second time on.
void checkSavesAlike(const std::string& text) {
    const auto again = model::parseProjectFile(text, nullptr, replayable);
    if (!again || again->branchesDropped) __builtin_trap();
    const std::string saved = model::serializeProjectFile(again->store, true);
    if (saved == text) return;
    if (withoutCounters(saved) != withoutCounters(text)) __builtin_trap();
    const auto third = model::parseProjectFile(saved, nullptr, replayable);
    if (!third || model::serializeProjectFile(third->store, true) != saved) __builtin_trap();
}

void checkHead(const model::VersionStore& store) {
    if (!model::checkInvariants(*store.head())) __builtin_trap();
}

}  // namespace

// The path project.open takes: the document, then its branches; then what
// undo, redo and merges walk in what it restored.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size > (1U << 20)) return 0;
    auto opened = model::parseProjectFile(
        std::string_view(reinterpret_cast<const char*>(data), size), nullptr, replayable);
    if (!opened) return 0;
    model::VersionStore& store = opened->store;
    for (const auto& branch : store.branches())
        if (!model::checkInvariants(*store.head(branch))) __builtin_trap();
    checkSavesAlike(model::serializeProjectFile(store, true));

    // Every branch: all the way down and back up. Each step lands on a saved
    // version (a walk off the branch would trap in at() or here).
    constexpr int kSteps = 4096;
    for (const auto& branch : store.branches()) {
        if (!store.switchBranch(branch)) continue;
        int steps = 0;
        while (steps++ < kSteps && store.undo()) checkHead(store);
        while (steps++ < 2 * kSteps && store.redo()) checkHead(store);
    }
    // Merges into main with a replayer that changes nothing: the history
    // walks (forks, replays held, remaps) are the real ones.
    if (!store.switchBranch("main")) __builtin_trap();
    const auto replay = [](const model::Session& base, const model::RecordedTxn& recorded,
                           std::uint64_t version) -> supple::Result<model::Replayed> {
        for (std::size_t k = 0; k < recorded.size; ++k) (void)recorded.at(k, {});
        model::EditTxn txn(base, version);
        auto session = txn.commit();
        if (!session) return std::move(session).error();
        return model::Replayed{std::move(*session), {}, {}};
    };
    const auto schemas = [](std::string_view command) -> const supple::json::Value* {
        const auto* info = supple::engine::engineCommands().find(command);
        return info ? &info->argsSchema : nullptr;
    };
    int merges = 0;
    for (const auto& branch : store.branches()) {
        if (branch == "main" || merges++ >= 8) continue;
        (void)store.merge(branch, "main", replay, schemas);
        checkHead(store);
    }
    return 0;
}
