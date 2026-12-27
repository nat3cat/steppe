// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/launch_captures.h"

#include <cmath>
#include <utility>
#include "launcher/launch_commit.h"

namespace supple::engine {
namespace {
// A capture that has begun: placed, and heard a frame. One turned on while
// stopped is placed at once (it begins where playing starts), its launches
// already holding what each track plays then; turned off before playing,
// it has captured nothing.
bool begun(const LaunchCapture& c) { return c.placed && c.frames > 0; }

// Whether the first-parent line of `at`, or a line merged into it, holds `in`.
// `seen`: versions walked already, so shared history after merges is walked
// once.
bool reachesCommit(const model::VersionStore& store, std::uint64_t at, std::uint64_t in,
                   std::set<std::uint64_t>& seen) {
    while (at > in) {  // ids grow from parent to child, replays included
        if (!seen.insert(at).second) return false;
        const model::Version* v = store.version(at);
        // Not retained (a source step a budget squash folded away): say it
        // is uncommitted, the side that warns.
        if (!v) return false;
        // A merge's replayed step stands for its source: the commit itself,
        // or a later step of its line.
        if (v->replayOf >= in && reachesCommit(store, v->replayOf, in, seen)) return true;
        // A merge's last step: its second parent is the merged branch's head.
        if (v->parents.size() > 1 && reachesCommit(store, v->parents[1], in, seen)) return true;
        if (v->parents.empty()) return false;
        at = v->parents[0];
    }
    return at == in;
}
}  // namespace

LaunchCaptures::LaunchCaptures(EditHistory& history) : history_(history) { history.follow(*this); }

void LaunchCaptures::engineStopping(CaptureEnd why) {
    if (!engine_) return;
    const bool running = engine_->launchCapturing();
    if (running) (void)engine_->captureLaunches(false);
    keepRunning(running ? why : CaptureEnd::None);
    engine_ = nullptr;
}

void LaunchCaptures::clear() {
    kept_.reset();
    pending_.reset();
    pins_.clear();
}

void LaunchCaptures::headMoved() {
    if (!engine_ && !kept_) return;
    prunePins(engine_ ? engine_->launchCapture() : std::nullopt);
    // What is launched from now on is this version's.
    const std::uint64_t version = history_.head().version;
    if (engine_) pins_.try_emplace(version, history_.versions().pin(version));
}

void LaunchCaptures::nameLaunches(LaunchCapture& capture, std::uint64_t version) const {
    std::map<std::uint64_t, model::VersionStore::Correspondence> known;
    for (LaunchLogEntry& e : capture.launches) {
        if (!e.version) continue;
        auto it = known.find(*e.version);
        if (it == known.end())
            it = known.emplace(*e.version, history_.versions().correspondence(*e.version, version))
                     .first;
        const auto& ids = it->second;
        const auto track = ids.match(e.track), clip = ids.match(e.clip);
        e.elsewhere = !track || (e.action == LaunchLogEntry::Action::Clip && !clip);
        if (e.elsewhere) continue;
        e.track = *track;
        if (e.action == LaunchLogEntry::Action::Clip) e.clip = *clip;
        if (e.scene) e.scene = ids.match(*e.scene);
        e.version = version;
    }
}

// Every reader of the capture comes here, and keepRunning checks the same
// rule, so the kept capture is dropped the first time anyone looks after a
// newer one has begun: when that is asked does not change what is kept.
std::optional<CaptureView> LaunchCaptures::current() { return currentOn(history_.head().version); }

std::optional<CaptureView> LaunchCaptures::currentOn(std::uint64_t version) {
    auto running = engine_ ? engine_->launchCapture() : std::nullopt;
    if (running && begun(*running)) kept_.reset();
    prunePins(running);
    if (kept_) return described(*kept_, version);
    if (!running) return std::nullopt;
    const double rate = engine_->config().sampleRate;
    return described({.capture = std::move(*running), .sampleRate = rate}, version);
}

CaptureView LaunchCaptures::described(CaptureView view, std::uint64_t version) const {
    nameLaunches(view.capture, version);
    view.commit = commitOf(view.capture);
    const model::Session session = history_.view();  // holds the time map
    const time::TimeMap& tm = *session.timeMap;
    const double rate = view.sampleRate > 0 ? view.sampleRate : 48000.0;
    const CapturedPerformance perf = performanceOf(view.capture, view.sampleRate, session);
    view.seconds = double(perf.frames) / rate;
    view.startBeat = tm.beatAt(double(perf.start) / rate);
    view.endBeat = tm.beatAt(double(perf.start + perf.frames) / rate);
    view.replacedOnBegin = view.kept && engine_ && engine_->launchCapturing();
    view.held = heldLaunches(perf).size();
    view.holdsPerformance = begun(view.capture) && holdsLaunches(perf);
    return view;
}

CaptureCommit LaunchCaptures::commitOf(const LaunchCapture& c) const {
    const std::uint64_t in = c.committedIn;
    if (in == 0) return CaptureCommit::None;
    // Set only once the commit's transaction committed, and the version is
    // pinned, so it is never squashed or collected. Committed while the head
    // reaches it: by first parents (an undo takes it back, a redo restores
    // it), or through a merge of a line that holds it.
    const model::VersionStore& store = history_.versions();
    std::set<std::uint64_t> seen;
    return reachesCommit(store, store.headVersion(store.branch()), in, seen)
               ? CaptureCommit::Committed
               : CaptureCommit::Undone;
}

bool LaunchCaptures::uncommitted() {
    const auto c = current();
    return c && c->holdsPerformance && c->commit != CaptureCommit::Committed;
}

bool LaunchCaptures::kept() {
    (void)current();  // a newer capture that has begun replaces it
    return kept_.has_value();
}

void LaunchCaptures::markCommitted(std::uint64_t version) {
    if (history_.replaying()) return;  // a replayed launch.commit writes a recorded performance
    if (const auto c = current()) pending_ = Mark{version, c->kept};
}

std::function<void()> LaunchCaptures::saved() {
    return [this, pending = pending_] { pending_ = pending; };
}

void LaunchCaptures::committed(std::uint64_t version) {
    const auto mark = std::exchange(pending_, std::nullopt);
    if (!mark || mark->version != version) return;
    if (mark->kept) {
        if (!kept_) return;
        kept_->capture.committedIn = version;
    } else {
        if (!engine_) return;
        engine_->markCaptureCommitted(version);
    }
    if (auto lease = history_.versions().pin(version)) pins_[version] = std::move(lease);
    prunePins(engine_ ? engine_->launchCapture() : std::nullopt);
}

void LaunchCaptures::prunePins(const std::optional<LaunchCapture>& running) {
    std::set<std::uint64_t> wanted;
    if (engine_) {
        wanted = engine_->launchVersions();
        wanted.insert(history_.head().version);
    }
    if (running) wanted.insert(running->committedIn);
    if (kept_) {
        wanted.insert(kept_->capture.committedIn);
        for (const LaunchLogEntry& e : kept_->capture.launches)
            if (e.version) wanted.insert(*e.version);
    }
    std::erase_if(pins_, [&](const auto& pin) { return !wanted.contains(pin.first); });
}

void LaunchCaptures::keepRunning(CaptureEnd endedBy) {
    if (!engine_) return;
    if (auto c = engine_->launchCapture(); c && begun(*c))
        kept_ = CaptureView{.capture = std::move(*c),
                            .sampleRate = engine_->config().sampleRate,
                            .kept = true,
                            .endedBy = endedBy};
}

void LaunchCaptures::dropKept() {
    kept_.reset();
    prunePins(engine_ ? engine_->launchCapture() : std::nullopt);
}

std::optional<std::string> LaunchCaptures::keptWarning() {
    if (!kept() || !uncommitted()) return std::nullopt;
    const char* then = kept_->endedBy == CaptureEnd::EngineStop
                           ? " was running when the engine stopped: it ended there and is kept "
                             "uncommitted; launch.commit writes it"
                       : kept_->endedBy == CaptureEnd::Device
                           ? " was running when the audio device restarted: it ended there and "
                             "is kept uncommitted; launch.commit writes it"
                           : " is kept uncommitted: launch.commit writes it";
    return "launch: " + line(described(*kept_, history_.head().version), then);
}

std::optional<std::string> LaunchCaptures::replaceWarning() {
    if ((engine_ && engine_->launchCapturing()) || !uncommitted()) return std::nullopt;
    return "launch: this capture replaces " +
           line(*current(),
                ", uncommitted, once it begins; launch.capture {on: false} before then, "
                "and launch.commit, keep it");
}

std::string LaunchCaptures::line(const CaptureView& c, std::string_view then) {
    // Worded from the view's fields, the ones a client in-process reads.
    const auto beat = [](double b) { return json::formatDouble(std::round(b * 1000) / 1000); };
    return "the capture from beat " + beat(c.startBeat) + " to " + beat(c.endBeat) + " (" +
           std::to_string(c.held) + (c.held == 1 ? " launch" : " launches") + ", version " +
           std::to_string(c.capture.version) + ")" + std::string(then);
}
}  // namespace supple::engine
