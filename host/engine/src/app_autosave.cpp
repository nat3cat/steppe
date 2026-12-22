// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's autosaves, and running plug-ins' states.
#include <algorithm>
#include "app/autosaves.h"
#include "app/project_file.h"
#include "app/scratch_session.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/model/freeze.h"
#include "supple/model/project_file.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

namespace {
constexpr std::uint64_t kAutosaveIntervalMs = 60'000;
constexpr std::size_t kAutosaveKeep = 5;
}  // namespace

fs::path EngineApp::autosaveDir() const {
    return file_->path.empty() ? scratchSession_->folder() : autosaveFolder(file_->path);
}

fs::path EngineApp::newerAutosave(const fs::path& project) const {
    if (project.empty()) return {};
    const auto newer =
        autosavesAfter(project, project == file_->path ? file_->through : std::nullopt);
    return newer.empty() ? fs::path() : newer.front();
}

std::optional<std::uint64_t> EngineApp::autosaveDueMs() const {
    if (autosaveDir().empty() || versions().heads() == written_.heads) return std::nullopt;
    return written_.ms + kAutosaveIntervalMs;
}

bool EngineApp::captureFxState(model::Id id, Error* failure) {
    // A frozen home locks its racks' plug-ins (ADR-0075): their state stays.
    if (history_.open() || model::frozenOwner(head(), id) || model::frozenRackHome(head(), id))
        return false;
    const model::FxInstance* fx = head().fx.find(id);
    if (!fx) return false;
    auto current = pool_->currentState(id, *fx);
    if (!current) {
        if (failure) *failure = current.error();
        return false;
    }
    auto blob = std::move(*current);
    if (!blob) return false;
    const std::string hash = "sha256:" + sha256Hex(blob->data);
    if (fx->state == hash) return false;
    cmd::Origin origin{cmd::Origin::Type::Internal, "plugin", ""};
    origin.gesture = "state:" + id.str();  // later changes to it join this step
    auto txid = beginTransaction(origin, "Plug-in state");
    if (!txid) return false;
    // Logged as fx.state.capture, so a merge replays it on another branch.
    auto args = json::Value::object({{"fx", id.str()}, {"state", hash}});
    history_.record("fx.state.capture", std::move(args));
    txn().putBlob(hash, std::move(blob));
    model::FxInstance next = *fx;
    next.state = hash;
    const std::string previous = fx->state.value_or("");
    txn().put<model::FxInstance>(id, std::move(next));
    pool_->acknowledgeOutputState(id, hash);  // the instance holds it: no reload
    if (!commitTransaction(*txid)) {
        (void)rollbackTransaction(*txid);
        pool_->acknowledgeOutputState(id, previous);
        return false;
    }
    return true;
}

void EngineApp::captureFxStates(const std::vector<model::Id>& fx,
                                std::vector<schema::Warning>* failures) {
    for (model::Id id : fx) {
        Error failure;
        if (captureFxState(id, failures ? &failure : nullptr) || failure.code.empty()) continue;
        const model::Session& s = head();
        const model::FxInstance* instance = s.fx.find(id);
        std::string where = instance ? instance->plugin.name : id.str();
        if (const auto track = model::trackOfFx(s, id))
            if (const model::Track* t = s.tracks.find(*track)) where += " on " + t->name;
        failures->push_back({"fx.state",
                             where + ": its current state could not be read (" + failure.message +
                                 "); the state saved before is kept",
                             "/fx/" + id.str()});
    }
}

void EngineApp::captureRunningStates(std::vector<schema::Warning>* failures) {
    std::vector<model::Id> running;
    for (const auto& e : head().fx) running.push_back(e.id);
    captureFxStates(running, failures);
}

void EngineApp::autosave() {
    const Status written = writeAutosave();
    written_.ms = serviceClockMs();  // after a failure too: the next try waits an interval
    if (!written) {
        emit("engine.error", json::Value(written.error().toString()));
        return;
    }
    written_.heads = versions().heads();
}

Status EngineApp::writeAutosave() {
    if (file_->path.empty()) scratchSession_->hold();
    const fs::path dir = autosaveDir();
    std::vector<fs::path> kept = autosavesIn(dir);
    // Numbered above every autosave here and every one the project file holds, even when those
    // are gone: a number says which is newer.
    const std::uint64_t last =
        std::max(kept.empty() ? 0 : autosaveIndex(kept.front().filename().string()).value_or(0),
                 file_->path.empty() ? 0 : file_->through.value_or(0));
    if (last >= model::kAutosaveNumberMax)
        return Error("autosave.index", "autosave numbering is exhausted", dir.string(),
                     "move the highest numbered autosave to a backup name, or save the project "
                     "under a new name to number afresh");
    SUPPLE_TRY(file_->checkpointJournals());
    const fs::path file = dir / ("autosave-" + std::to_string(last + 1) + ".json");
    SUPPLE_TRY(writeFileAtomic(file, model::serializeProjectFile(versions())));
    file_->dropSavedJournals();
    kept.insert(kept.begin(), file);
    for (; kept.size() > kAutosaveKeep; kept.pop_back()) {
        std::error_code ignored;
        fs::remove(kept.back(), ignored);
    }
    return okStatus();
}

}  // namespace supple::engine
