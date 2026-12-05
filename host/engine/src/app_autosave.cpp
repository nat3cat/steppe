// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's autosaves and recording journals.
#include "app_internal.h"
#include "audition_loader.h"
#include "clip_launcher.h"
#include "file_platform.h"
#include "launch_commit.h"
#include "media_files.h"
#include "module_library.h"
#include "rack_runtime.h"
#include "runtime_protection.h"
#include "session_lock.h"
#include "source_preparation.h"
#include "supple/engine/app.h"
#include "supple/model/comp.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/numeric.h"
#include "suspects.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <numbers>
#include <set>
#include <string_view>
#include <thread>
#include <tuple>

#include "supple/audio/audio_file.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/closest.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/clap/semantic_params.h"
#include "supple/diagnostics/reports.h"
#include "supple/dsp/oversampler.h"
#include "supple/engine/jack.h"
#include "supple/model/env_shape.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"
#include "supple/product.h"

#include "../../dsp-commands/script_library.h"
#include "meters.h"
#include "recording.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

fs::path EngineApp::autosaveDir() const {
    if (projectPath_.empty()) return options_.scratchDir;  // an unsaved project's (ADR-0078)
    return projectPath_.parent_path() / (projectPath_.filename().string() + "-data");
}

std::optional<std::uint64_t> autosaveIndex(std::string_view name) {
    constexpr std::string_view prefix = "autosave-", suffix = ".json";
    if (!name.starts_with(prefix) || !name.ends_with(suffix)) return std::nullopt;
    name.remove_prefix(prefix.size());
    name.remove_suffix(suffix.size());
    std::uint64_t index = 0;
    const auto parsed = std::from_chars(name.data(), name.data() + name.size(), index);
    // Above the largest count a project file holds, it is not an autosave.
    if (parsed.ec != std::errc{} || parsed.ptr != name.data() + name.size() || index == 0 ||
        index > model::kAutosaveNumberMax)
        return std::nullopt;
    return index;
}

fs::path EngineApp::newerAutosave(const fs::path& project) const {
    if (project.empty()) return {};
    std::error_code ec;
    const fs::path dir = project.parent_path() / (project.filename().string() + "-data");
    if (!fs::is_directory(dir, ec)) return {};
    // The open project's file says which autosaves it holds; another file,
    // or one written before 2.15, goes by file time.
    const std::optional<std::uint64_t> through =
        project == projectPath_ ? autosavedThrough_ : std::nullopt;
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
    if (txn_ || !pool_ || model::frozenOwner(head(), id) || model::frozenRackHome(head(), id))
        return false;
    const model::FxInstance* fx = head().fx.find(id);
    host::Instance* instance = pool_->find(id);
    // Semantic plug-ins keep their patch in the model already.
    if (!fx || fx->patch || !instance || instance->info().semantic || pool_->failure(id))
        return false;
    auto saved = instance->saveState();
    if (!saved) {
        if (failure) *failure = saved.error();
        return false;
    }
    if (saved->empty()) return false;
    const std::string hash = "sha256:" + sha256Hex(*saved);
    if (fx->state == hash) return false;
    cmd::Origin origin{cmd::Origin::Type::Internal, "plugin", ""};
    origin.gesture = "state:" + id.str();  // later changes to it join this step
    auto txid = beginTransaction(origin, "Plug-in state");
    if (!txid) return false;
    // Logged as fx.state.capture, so a merge replays it on another branch.
    json::Value args = json::Value::object();
    args["fx"] = id.str();
    args["state"] = hash;
    record_.invocations.push_back({"fx.state.capture", std::move(args)});
    txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{std::move(*saved)}));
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
    const fs::path dir = autosaveDir();
    if (dir.empty()) return;
    if (projectPath_.empty()) holdScratch();
    // Rotate: the next free index, then the oldest files over the keep count go.
    std::uint64_t next = 1;
    std::vector<std::pair<std::uint64_t, fs::path>> existing;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        const auto n = autosaveIndex(name);
        if (!n) continue;
        if (*n == model::kAutosaveNumberMax) {
            emit(
                "engine.error",
                json::Value(Error("autosave.index", "autosave numbering is exhausted", dir.string(),
                                  "move the highest numbered autosave to a backup name and retry")
                                .toString()));
            autosaveMs_ = serviceClockMs();
            return;
        }
        next = std::max(next, *n + 1);
        existing.push_back({*n, it->path()});
    }
    // Past what the project file holds, even when its autosaves are gone.
    if (!projectPath_.empty() && autosavedThrough_ && *autosavedThrough_ >= next) {
        if (*autosavedThrough_ >= model::kAutosaveNumberMax) {
            emit(
                "engine.error",
                json::Value(Error("autosave.index", "autosave numbering is exhausted", dir.string(),
                                  "save the project under a new name to number afresh")
                                .toString()));
            autosaveMs_ = serviceClockMs();
            return;
        }
        next = *autosavedThrough_ + 1;
    }
    const fs::path file = dir / ("autosave-" + std::to_string(next) + ".json");
    auto st = checkpointRecordingJournals();
    if (st) st = writeFileAtomic(file, model::serializeProjectFile(*versions_));
    if (!st) {
        emit("engine.error", json::Value(st.error().toString()));
        autosaveMs_ = serviceClockMs();  // try again after an interval, not every tick
        return;
    }
    dropSavedRecordingJournals();
    existing.push_back({next, file});
    std::sort(existing.begin(), existing.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    while (static_cast<int>(existing.size()) > kAutosaveKeep) {
        std::error_code ignored;
        fs::remove(existing.front().second, ignored);
        existing.erase(existing.begin());
    }
    autosaveHeads_ = versions_->heads();
    autosaveMs_ = serviceClockMs();
    autosaveMarked_ = true;
}

namespace {
fs::path audioJournalWave(const fs::path& journal) {
    auto stem = journal.filename().string();
    stem.resize(stem.size() - std::string_view(".audio.jsonl").size());
    return journal.parent_path() / (stem + ".wav");
}
}  // namespace
Status EngineApp::checkpointRecordingJournals() {
    for (const auto& journal : recordingJournalsPending_) {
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
    for (const fs::path& journal : recordingJournalsPending_) {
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
    recordingJournalsPending_ = std::move(kept);
}

}  // namespace supple::engine
