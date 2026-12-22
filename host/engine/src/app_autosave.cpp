// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's autosaves and recording journals.
#include <algorithm>
#include <string_view>
#include "app/autosaves.h"
#include "app/scratch_session.h"
#include "app_internal.h"
#include "rack_runtime.h"
#include "recording_files.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/model/freeze.h"
#include "supple/model/project_file.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

fs::path EngineApp::autosaveDir() const {
    if (file_.path.empty()) return scratchSession_->folder();  // an unsaved project's (ADR-0078)
    return file_.path.parent_path() / (file_.path.filename().string() + "-data");
}

fs::path EngineApp::newerAutosave(const fs::path& project) const {
    if (project.empty()) return {};
    std::error_code ec;
    const fs::path dir = project.parent_path() / (project.filename().string() + "-data");
    if (!fs::is_directory(dir, ec)) return {};
    // The open project's file says which autosaves it holds; another file,
    // or one written before 2.15, goes by file time.
    const std::optional<std::uint64_t> through =
        project == file_.path ? file_.through : std::nullopt;
    fs::file_time_type written{};
    if (!through) {
        written = fs::last_write_time(project, ec);
        if (ec) return {};
    }
    fs::path best;
    std::uint64_t bestIndex = 0;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& candidate = it->path();
        const auto index = autosaveIndex(candidate.filename().string());
        if (!index || *index <= bestIndex) continue;
        std::error_code fileError;
        if (!fs::is_regular_file(fs::symlink_status(candidate, fileError))) continue;
        if (through ? *index <= *through
                    : fs::last_write_time(candidate, fileError) <= written || fileError)
            continue;
        best = candidate;
        bestIndex = *index;
    }
    return best;
}

bool EngineApp::captureFxState(model::Id id, Error* failure) {
    // A frozen home locks its racks' plug-ins (ADR-0075): their state stays.
    if (history_.open() || !pool_ || model::frozenOwner(head(), id) ||
        model::frozenRackHome(head(), id))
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

void EngineApp::autosave() {
    const Status written = writeAutosave();
    autosaveMs_ = serviceClockMs();  // after a failure too: the next try waits an interval
    if (!written) {
        emit("engine.error", json::Value(written.error().toString()));
        return;
    }
    autosaveHeads_ = versions().heads();
    autosaveMarked_ = true;
}

Status EngineApp::writeAutosave() {
    if (file_.path.empty()) scratchSession_->hold();
    const fs::path dir = autosaveDir();
    std::vector<fs::path> kept = autosavesIn(dir);
    // Numbered above every autosave here and every one the project file holds, even when those
    // are gone: a number says which is newer.
    const std::uint64_t last =
        std::max(kept.empty() ? 0 : autosaveIndex(kept.front().filename().string()).value_or(0),
                 file_.path.empty() ? 0 : file_.through.value_or(0));
    if (last >= model::kAutosaveNumberMax)
        return Error("autosave.index", "autosave numbering is exhausted", dir.string(),
                     "move the highest numbered autosave to a backup name, or save the project "
                     "under a new name to number afresh");
    SUPPLE_TRY(checkpointRecordingJournals());
    const fs::path file = dir / ("autosave-" + std::to_string(last + 1) + ".json");
    SUPPLE_TRY(writeFileAtomic(file, model::serializeProjectFile(versions())));
    dropSavedRecordingJournals();
    kept.insert(kept.begin(), file);
    for (; kept.size() > kAutosaveKeep; kept.pop_back()) {
        std::error_code ignored;
        fs::remove(kept.back(), ignored);
    }
    return okStatus();
}

namespace {
fs::path audioJournalWave(const fs::path& journal) {
    auto stem = journal.filename().string();
    stem.resize(stem.size() - std::string_view(".audio.jsonl").size());
    return journal.parent_path() / (stem + ".wav");
}
}  // namespace
Status EngineApp::checkpointRecordingJournals() {
    for (const auto& journal : file_.journals) {
        if (!detail::isAudioJournal(journal)) continue;
        const auto wav = audioJournalWave(journal);
        // A prior writer sync may have failed; never retire its recovery
        // metadata on the strength of a durable project but volatile audio.
        SUPPLE_TRY(syncFile(wav));
        SUPPLE_TRY(syncParentDirectories(wav));
    }
    return okStatus();
}
void EngineApp::dropSavedRecordingJournals() {
    std::vector<fs::path> kept;
    for (const fs::path& journal : file_.journals) {
        if (detail::isAudioJournal(journal)) {
            const auto wav = audioJournalWave(journal);
            auto side = detail::readSidecar(wav, wav.parent_path());
            // Metadata failure leaves the journal, including across retry.
            if (!side || !side->frames) {
                const auto inspected = audio::inspectWavStream(wav);
                if (!inspected || inspected->fileFrames != 0) {
                    kept.push_back(journal);
                    continue;
                }
            }
        }
        std::error_code ec;
        fs::remove(journal, ec);
        if (ec) kept.push_back(journal);
    }
    file_.journals = std::move(kept);
}

}  // namespace supple::engine
