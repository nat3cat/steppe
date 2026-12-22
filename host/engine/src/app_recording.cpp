// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's commits of recorded takes.
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <set>
#include <string_view>
#include <tuple>
#include "app/project_file.h"
#include "app/recording_check.h"
#include "app/recording_hashes.h"
#include "app/take_placement.h"
#include "app_internal.h"
#include "music_midi.h"
#include "recording_files.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/model/comp.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/numeric.h"
#include "supple/model/take_copy.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

Result<std::vector<RecordedInfo>> EngineApp::commitTakes(const std::vector<RecordedTake>& takes,
                                                         std::string_view label, bool mayStack) {
    // A refusal leaves the project as it was and the recordings where they are, with their
    // journals: say so.
    const bool recorded = std::any_of(takes.begin(), takes.end(), [](const RecordedTake& r) {
        return r.frames > 0 || !r.midi.empty();
    });
    // A pass whose own placement is out of bounds is unusable as it is, to project.recover too:
    // its files are kept, nothing more is promised.
    {
        const model::Session initial = view();
        for (const auto& r : takes)
            if (auto bounds = passBounds(initial, r); !bounds) {
                Error e = std::move(bounds).error();
                e.message += " (the recordings are kept where they were made)";
                return e;
            }
    }
    auto done = commitTakesNow(takes, label, mayStack);
    // project.recover (mayStack false) is what the suffix points at: not on its own refusal.
    if (!done && recorded && mayStack) {
        Error e = std::move(done).error();
        e.message += " (the recording is kept: project.recover places it)";
        return e;
    }
    return done;
}

Result<std::vector<RecordedInfo>> EngineApp::commitTakesNow(const std::vector<RecordedTake>& takes,
                                                            std::string_view label, bool mayStack) {
    // Decided once, here, and stored in record.commit's arguments, so that a replay (another
    // branch, redo, a merge) builds the same project whatever the setting is then (ADR-0103).
    const bool stack = mayStack && stackRecordedTakes_;
    std::vector<std::pair<Id, RecordedTake>> unhashed;
    const model::Session initial = view();  // commitTakes checked the passes' bounds
    auto txnId = beginTransaction({cmd::Origin::Type::Internal, "engine", ""}, label);
    if (!txnId) return std::move(txnId).error();
    // Every error return below leaves the project as it was: an open transaction would answer
    // history.nested to every later edit. (commitTransaction closes it itself, whatever it
    // returns.)
    struct Rollback {
        EngineApp& app;
        std::uint64_t id;
        bool armed = true;
        ~Rollback() {
            if (armed) (void)app.rollbackTransaction(id);
        }
    } rollback{*this, *txnId};
    std::vector<RecordedInfo> out;
    // One undo step, with contiguous groups retaining each recording's punch.
    // record.commit already has a top-level punch: no argument/schema change.
    const fs::path media =
        projectDir().empty() ? fs::path() : projectDir() / head().project->mediaDir;
    auto punchFor = [&](const RecordedTake& take) {
        if (!take.punch) return transport_.punch();
        const auto& p = *take.punch;
        const double rate = take.sampleRate > 0 ? take.sampleRate : initial.project->sampleRate;
        return TransportRange{p.enabled, static_cast<double>(p.start) / rate,
                              static_cast<double>(p.end) / rate};
    };
    for (std::size_t first = 0; first < takes.size();) {
        const auto punch = punchFor(takes[first]);
        auto last = first + 1;
        while (last < takes.size()) {
            const auto other = punchFor(takes[last]);
            if (other.enabled != punch.enabled || other.start != punch.start ||
                other.end != punch.end)
                break;
            ++last;
        }
        const std::vector<RecordedTake> group(takes.begin() + static_cast<std::ptrdiff_t>(first),
                                              takes.begin() + static_cast<std::ptrdiff_t>(last));
        reportRecorded(group);
        auto placed = placeTakes(txn(), view(), group, placement(punch, stack));
        if (!placed) return std::move(placed).error();
        std::move(placed->infos.begin(), placed->infos.end(), std::back_inserter(out));
        std::move(placed->unhashed.begin(), placed->unhashed.end(), std::back_inserter(unhashed));
        history_.record("record.commit", detail::recordCommitArgs(group, punch, media, stack));
        first = last;
    }
    if (takes.empty())
        history_.record("record.commit",
                        detail::recordCommitArgs(takes, transport_.punch(), media, stack));
    rollback.armed = false;
    SUPPLE_TRY(commitTransaction(*txnId));
    // A pass's own warnings went out as record.warning events as it was placed. The commit's
    // (where a take went: take stacking's, the take.comp's it made) follow now that the takes are
    // in the project, so a client sees every one whatever stopped the recording: a command from
    // any client, or the engine halting (ADR-0103).
    {
        std::set<std::tuple<std::string, std::string, std::string>> sent;
        for (const RecordedTake& r : takes)
            for (const Error& e : r.warnings) sent.insert({r.track.str(), e.code, e.message});
        for (const RecordedInfo& info : out) {
            if (!info.warnings) continue;
            for (const RecordingWarning& w : *info.warnings) {
                const std::string track = w.track.empty() ? info.track : w.track;
                if (!sent.insert({track, w.code, w.message}).second) continue;
                auto ev = json::Value::object({{"code", w.code},
                                               {"message", w.message},
                                               {"path", w.path},
                                               {"hint", w.hint},
                                               {"track", track},
                                               {"file", w.file.empty() ? info.file : w.file}});
                if (w.reason)  // the code's cause, as a command's has
                    ev["reason"] = std::string(model::reasonWord(*w.reason));
                emit("record.warning", std::move(ev));
            }
        }
    }
    // The takes are in the project now; owned journals go once a saved
    // file or autosave holds them (ADR-0080/0082). One that was not placed
    // keeps its journal: that is what project.recover reads.
    std::set<std::string> unplaced;
    for (const RecordedInfo& info : out)
        if (info.item.empty()) unplaced.insert(info.file);
    for (const RecordedTake& r : takes)
        if (unplaced.contains(r.file.string()))
            continue;
        else if (r.isMidi && !r.file.empty())
            file_->journals.push_back(r.file);
        else if (!r.isMidi && !r.journal.empty())
            file_->journals.push_back(r.journal);
    if (commands_)
        for (auto& [source, take] : unhashed) hashes_->start(source, std::move(take));
    return out;
}

void EngineApp::reportRecorded(const std::vector<RecordedTake>& takes) {
    for (const RecordedTake& r : takes) {
        for (const Error& e : r.warnings)
            emit("record.warning", json::Value::object({{"code", e.code},
                                                        {"message", e.message},
                                                        {"path", e.path},
                                                        {"hint", e.hint},
                                                        {"track", r.track.str()},
                                                        {"file", r.file.string()}}));
        if (!r.error.empty())
            transport_.reportFailure(
                {r.track, r.file, r.failure.value_or(Error("record.write", r.error))});
    }
}

Placement EngineApp::placement(const TransportRange& punch, bool stack) {
    Placement how;
    how.punch = punch;
    how.stack = stack;
    // The commit's own transaction is the one take.comp writes into (ADR-0103).
    if (stack && commands_ && commands_->registry().find("take.comp"))
        how.comp = [this](json::Value args,
                          std::vector<RecordingWarning>& warnings) -> Result<json::Value> {
            cmd::Context ctx = makeContext({cmd::Origin::Type::Internal, "record", ""});
            ctx.provide<const cmd::Registry>(commands_->registry());
            auto done = commands_->registry().find("take.comp")->invoke(args, ctx);
            for (const auto& w : ctx.warnings())
                warnings.push_back({w.code, w.message, w.path, {}, {}, {}});
            return done;
        };
    // Relative to the media folder when there is one (a saved project's or the scratch folder), so
    // a first save can move the files and keep the paths.
    if (!projectDir().empty()) how.media = projectDir() / view().project->mediaDir;
    return how;
}

Status EngineApp::replayRecording(const std::vector<RecordedTake>& takes,
                                  const TransportRange& punch, bool stack) {
    const model::Session s = view();
    for (const auto& r : takes) SUPPLE_TRY(passBounds(s, r));
    Placement how = placement(punch, stack);
    // Recorded before its hash was known: a version of the project may have it by now.
    how.knownHash = [this](const std::string& path) {
        std::string hash;
        versions().forEachVersion([&](const model::Version& v) {
            for (const auto& e : v.session->media)
                if (hash.empty() && e.value->path == path) hash = e.value->hash;
        });
        return hash;
    };
    SUPPLE_TRY(placeTakes(txn(), s, takes, how));
    return okStatus();
}

}  // namespace supple::engine
