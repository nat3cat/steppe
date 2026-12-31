// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/launch_control.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <utility>

#include "launcher/clip_launch.h"
#include "playback/plan.h"
#include "playback/plan_mix.h"
#include "rack/rack_process.h"
#include "supple/model/session.h"

namespace supple::engine::detail {

namespace {

model::Id trackOf(const LaunchAck& ack) {
    return {model::Kind::Track, static_cast<std::uint32_t>(ack.track)};
}

LaunchLogEntry returnEntry(model::Id track, const LaunchPlaced& at) {
    LaunchLogEntry r;
    r.runningFrame = at.stream;
    r.track = track;
    r.action = LaunchLogEntry::Action::Arrangement;
    r.anchorSample = at.anchorSample;
    r.anchorBeat = at.anchorBeat;
    r.epoch = at.epoch;
    r.songFrame = at.songFrame;
    return r;
}

TrackLaunch::Followed followedBy(const ClipPlayer& player) {
    switch (player.followed) {
        case FollowOutcome::Chords:
            return TrackLaunch::Followed::Chords;
        case FollowOutcome::Key:
            return TrackLaunch::Followed::Key;
        default:
            return TrackLaunch::Followed::None;
    }
}

}  // namespace

// --- Launching ---

// For all the clips of a launch together. Longer than a disk takes to answer: one
// that takes longer holds the launch up.
constexpr std::chrono::milliseconds kEntryWait{250};

std::optional<Error> LaunchControl::refused(const Plan& plan, const LaunchRequest& r) const {
    // The scene (r.scene) is not read: launchRefusals() answers a
    // scene from its clips' refusals, asked without it.
    const bool clip = r.action == LaunchLogEntry::Action::Clip;
    const Node* n = findNode(plan, r.track);
    if (!n || n->players.empty())
        return Error("launch.clip", r.track.str() + " has no clips to play", "",
                     "the track is frozen or has no clips");
    if (clip && playerOf(*n, r.clip) < 0)
        return Error(
            "launch.clip",
            r.clip.str() + " is not one of " + r.track.str() + "'s clips in the running plan", "",
            "wait for the edit to reach the engine, then launch again");
    return std::nullopt;
}

std::optional<Error> LaunchControl::refusal(const LaunchRequest& request) const {
    const Plan* plan = playback_.plan();
    if (!plan) return std::nullopt;
    return refused(*plan, request);
}

Result<LaunchPlaced> LaunchControl::queue(std::span<const LaunchRequest> requests,
                                          model::LaunchQuantize quantize, Slots into,
                                          const LaunchPlacer::Clock* clock) {
    const Plan* plan = playback_.plan();
    if (!plan)
        return Error("launch.engine", "no project is loaded in the engine", "",
                     "start the engine with a project first");
    for (const LaunchRequest& r : requests)
        if (auto refusal = refused(*plan, r)) return std::move(*refusal);
    // A clip's start is kept in memory; right after the edit that brought it, it
    // may still be on its way.
    if (into.empty()) {
        const auto until = std::chrono::steady_clock::now() + kEntryWait;
        for (const LaunchRequest& r : requests)
            if (r.action == LaunchLogEntry::Action::Clip) {
                const Node& node = *findNode(*plan, r.track);
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                    until - std::chrono::steady_clock::now());
                awaitEntry(*plan, node, playerOf(node, r.clip),
                           std::max(left, std::chrono::milliseconds{0}));
            }
    }

    // Prefer the frame worked out when this relocation began. If a later
    // relocation superseded it, there is no deadline to charge as missed.
    using Again = LaunchSlot::Again;
    std::optional<LaunchPlaced> again;
    struct Wanted {
        Later ifLater;
        std::int64_t anchor;
    };
    std::vector<Wanted> wanted;
    const auto epoch = clock ? clock->epoch : playback_.epoch();
    for (LaunchSlot* s : into) {
        const auto forEpoch = s->againEpoch.load(std::memory_order_acquire);
        if (forEpoch == epoch) again = s->again;
        const Again why = std::exchange(s->againWhy, Again::None);
        if (why == Again::NoFrame)
            wanted.push_back({Later::NoFrame, s->queuedAnchor});
        else if (why == Again::Frame && (forEpoch == epoch || forEpoch == UINT64_MAX))
            wanted.push_back(
                {forEpoch == epoch ? Later::Passed : Later::GivenUp, s->again.anchorSample});
    }
    // Publishing still checks the live horizons. If they have passed the whole
    // request, it is placed again with a fresh clock, in the same slots.
    for (int attempt = 0;; ++attempt) {
        auto placed = attempt == 0 && again
                          ? Result<LaunchPlaced>(*again)
                          : placer_.place(requests, quantize, besideBars(placer_.epoch()),
                                          attempt == 0 ? clock : nullptr);
        if (!placed) return placed;
        const auto accepted = publish(requests, quantize, *placed, into);
        if (!accepted) return accepted.error();
        if (!*accepted && attempt < 2) continue;
        placed->placing = !*accepted;
        for (const Wanted& w : wanted)
            if (placed->anchorSample != w.anchor)
                ++placedLater_[static_cast<std::size_t>(w.ifLater)];
        return placed;
    }
}

bool LaunchControl::spent(const LaunchSlot& s, std::uint64_t st, const Plan* plan) const {
    if (LaunchSlot::status(st) == LaunchSlot::kFree) return true;
    if (LaunchSlot::status(st) != LaunchSlot::kApplied ||
        !s.done.load().contains(s.required.load()))
        return false;
    // Heard: in its epoch, once the callback has played past its key; after it,
    // by its verdict.
    const std::uint64_t e = s.epoch.load();
    const std::uint64_t current = playback_.epoch();
    if (e == current) return playback_.playedStream(e) > slotKey(s, plan);
    return e < current && s.verdict.load(std::memory_order_acquire) == LaunchSlot::kHeard;
}

bool LaunchControl::replaced(const LaunchSlot& s) const {
    const auto it = newest_.find(static_cast<std::uint32_t>(s.track.load()));
    return it != newest_.end() && s.order < it->second;
}

bool LaunchControl::take(LaunchSlot& s, std::uint64_t st) {
    if (!s.state.compare_exchange_strong(st, LaunchSlot::next(st, LaunchSlot::kFree))) return false;
    if (LaunchSlot::status(st) == LaunchSlot::kApplied)
        log_.settleSlot(static_cast<int>(&s - queue_.slots().data()), LaunchSlot::generation(st));
    if (LaunchSlot::undecided(st)) queue_.dropQueued();
    return true;
}

LaunchSlot* LaunchControl::takeSlot(model::Id track, Slots taken) {
    const Plan* plan = playback_.plan();
    // Taking one fails if an executor decided it meanwhile: then look again.
    for (int tries = 0; tries < 16; ++tries) {
        LaunchSlot* pick = nullptr;
        std::uint64_t st = 0;
        const auto find = [&](auto&& fits) {
            for (LaunchSlot& s : queue_.slots()) {
                if (pick) return;
                const std::uint64_t now = s.state.load();
                if (!fits(s, now)) continue;
                pick = &s;
                st = now;
            }
        };
        find([&](const LaunchSlot& s, std::uint64_t now) {
            return LaunchSlot::waiting(now) && s.track.load() == track.n;
        });
        find([&](const LaunchSlot& s, std::uint64_t now) {
            return spent(s, now, plan) && std::ranges::find(taken, &s) == taken.end();
        });
        if (!pick) return nullptr;
        if (take(*pick, st)) return pick;
    }
    return nullptr;
}

void LaunchControl::freeSlot(LaunchSlot& s, std::uint64_t st) {
    s.cancelAgain();
    if (s.state.compare_exchange_strong(st, LaunchSlot::next(st, LaunchSlot::kFree)) &&
        LaunchSlot::undecided(st))
        queue_.dropQueued();
}

bool LaunchControl::voidSlot(LaunchSlot& s, std::uint64_t st) {
    if (!s.state.compare_exchange_strong(st, LaunchSlot::with(st, LaunchSlot::kVoided)))
        return false;
    if (LaunchSlot::undecided(st)) queue_.dropQueued();
    return true;
}

void LaunchControl::replaceOlder(LaunchSlot& s, model::Id track) {
    s.order = ++orderNext_;
    newest_[track.n] = s.order;
    for (LaunchSlot& other : queue_.slots()) {
        if (&other == &s || other.track.load() != track.n) continue;
        const std::uint64_t now = other.state.load();
        if (LaunchSlot::waiting(now)) freeSlot(other, now);
        other.cancelAgain();  // one applied and to be placed again is not, now
    }
}

void LaunchControl::write(LaunchSlot& s, const LaunchRequest& r, model::LaunchQuantize quantize,
                          const LaunchPlaced& placed) {
    s.request = r;
    s.quantize = quantize;
    s.track.store(r.track.n, std::memory_order_relaxed);
    s.clip.store(r.clip.n, std::memory_order_relaxed);
    s.scene.store(r.scene ? r.scene->n : 0, std::memory_order_relaxed);
    s.action.store(static_cast<std::uint8_t>(r.action), std::memory_order_relaxed);
    s.done.store({}, std::memory_order_relaxed);
    s.required.store(playback_.anticipative() ? kBothBits : kLiveBit, std::memory_order_relaxed);
    s.epoch.store(placed.epoch, std::memory_order_relaxed);
    s.target.store(placed.stream, std::memory_order_relaxed);
    s.key.store(INT64_MIN, std::memory_order_relaxed);
    s.keyAtSwitch.store(false, std::memory_order_relaxed);
    s.verdict.store(LaunchSlot::kNoVerdict, std::memory_order_relaxed);
    s.left.store({}, std::memory_order_relaxed);
    s.anchorSample.store(placed.anchorSample, std::memory_order_relaxed);
    s.songFrame.store(placed.songFrame, std::memory_order_relaxed);
    s.songBehind = 0;
    s.anchorBeat.store(placed.anchorBeat, std::memory_order_relaxed);
    s.retimes.store(log_.retimesTo(placed.epoch), std::memory_order_relaxed);
    s.shift.store(besideBars(placed.epoch), std::memory_order_relaxed);
    s.playStart.store(!playback_.playRequested() && !placer_.relocating(),
                      std::memory_order_relaxed);
}

Result<bool> LaunchControl::publish(std::span<const LaunchRequest> requests,
                                    model::LaunchQuantize quantize, const LaunchPlaced& placed,
                                    Slots into) {
    // Every ack in first, so each applied slot's log entries exist before a
    // slot is chosen; and what is known unheard taken back, so that with no
    // service in between a track's launches do not pile up.
    readAcks();
    if (into.empty()) takeBackUnheard();
    // Every slot before one of them is written: a launch that does not find
    // enough of them leaves none of its tracks waiting.
    std::vector<LaunchSlot*> slots;
    for (std::size_t i = 0; i < requests.size(); ++i) {
        LaunchSlot* slot = into.empty() ? takeSlot(requests[i].track, slots) : into[i];
        if (!slot || (!into.empty() && !take(*slot, slot->state.load())))
            return Error("launch.queue", "too many launches are waiting", "",
                         "wait for the queued launches to play");
        slots.push_back(slot);
    }
    const std::uint64_t launch = queue_.openLaunch();
    std::vector<std::pair<LaunchSlot*, std::uint64_t>> published;
    published.reserve(requests.size());
    for (std::size_t i = 0; i < requests.size(); ++i) {
        LaunchSlot* slot = slots[i];
        if (into.empty()) {
            replaceOlder(*slot, requests[i].track);
            slot->together = launch;
            slot->version.reset();
            if (const model::Session* session = playback_.session())
                slot->version = session->version;
        }
        write(*slot, requests[i], quantize, placed);
        slot->launch.store(launch, std::memory_order_relaxed);
        slotWritten();
        queue_.addQueued();
        const std::uint64_t pending = LaunchSlot::next(slot->state.load(), LaunchSlot::kPending);
        slot->state.store(pending);  // sequentially consistent: before the horizons below
        // Pending in its epoch now, it is the executors' as any launch. Not
        // before: a renderer holding for it would see it free meanwhile.
        slot->cancelAgain();
        published.push_back({slot, pending});
    }
    slotsPending();
    // Decided once, for every target of every slot, so that a scene's tracks
    // stay together: taken if each executor running one will read its slot
    // before it passes its frame, and none has met one undecided since.
    const Plan* plan = playback_.plan();
    const bool reachable = std::ranges::all_of(published, [&](const auto& each) {
        return placer_.reachable(*plan, each.first->request, placed.epoch, placed.stream);
    });
    if (reachable) slotsReachable();
    const bool taken = queue_.decide(launch, reachable);
    const auto decided = taken ? LaunchSlot::kCommitted : LaunchSlot::kMissed;
    for (auto& [slot, st] : published) {
        // An executor that met its frame since then has done the same already.
        std::uint64_t expect = st;
        const bool ours =
            slot->state.compare_exchange_strong(expect, LaunchSlot::with(st, decided));
        if (taken) slotCommitted();
        if (taken || !ours) continue;
        queue_.dropQueued();
        if (slot->playStart.load(std::memory_order_relaxed))
            queue_.playStartMissed(LaunchFaults::PlayStartMiss::Publishing);
    }
    if (into.empty()) playback_.wakeRenderer();  // placeAgain wakes once for all of them
    return taken;
}

// --- What was heard ---

void LaunchControl::readAcks() {
    const auto logged = log_.size();
    bool added = false;
    for (const Side side : {Side::Renderer, Side::Callback}) {
        LaunchAck ack;
        while (queue_.popAck(side, ack)) {
            added = true;
            if (ack.returned) {
                logReturn(ack);
                continue;
            }
            LaunchLogEntry e;
            e.runningFrame = ack.stream;
            e.track = trackOf(ack);
            e.action = static_cast<LaunchLogEntry::Action>(ack.action);
            if (e.action == LaunchLogEntry::Action::Clip)
                e.clip = {model::Kind::Clip, static_cast<std::uint32_t>(ack.clip)};
            e.anchorSample = ack.anchorSample;
            e.anchorBeat = ack.anchorBeat;
            e.songFrame = ack.songFrame;
            if (ack.slot >= 0) {
                const LaunchSlot& s = queue_.slots()[static_cast<std::size_t>(ack.slot)];
                if (LaunchSlot::generation(s.state.load()) == ack.slotGeneration) {
                    e.songFrame -= s.songBehind;
                    e.version = s.version;
                }
            }
            e.epoch = ack.epoch;
            if (ack.scene != 0)
                e.scene = model::Id{model::Kind::Scene, static_cast<std::uint32_t>(ack.scene)};
            log_.add(e, {.key = ack.key,
                         .slot = ack.slot,
                         .generation = ack.slotGeneration,
                         .tempo = ack.tempo});
        }
    }
    if (!added) return;
    log_.sort(logged);  // the two executors' acks interleave
    acksAdded_ = true;
}

void LaunchControl::readHeardEnds() const {
    // Each epoch the callback has left, once.
    const std::uint64_t entered = queue_.entered();
    for (; judgedUpTo_ < entered; ++judgedUpTo_)
        judgedEnds_[judgedUpTo_] = queue_.heardEnd(judgedUpTo_);
}

std::optional<std::optional<std::int64_t>> LaunchControl::judgedEnd(std::uint64_t epoch) const {
    readHeardEnds();
    const auto it = judgedEnds_.find(epoch);
    if (it == judgedEnds_.end()) return std::nullopt;
    return it->second;
}

bool LaunchControl::unheardApplied(const LaunchSlot& s) const {
    return LaunchSlot::status(s.state.load()) == LaunchSlot::kApplied &&
           s.epoch.load() < playback_.epoch() &&
           s.verdict.load(std::memory_order_acquire) != LaunchSlot::kHeard;
}

bool LaunchControl::appliedAhead(const LaunchSlot& s, std::uint64_t epoch, const Plan* plan) const {
    return s.epoch.load() == epoch && playback_.playedStream(epoch) <= slotKey(s, plan);
}

std::optional<bool> LaunchControl::heard(std::size_t i) const {
    const LaunchLog::Meta& m = log_.meta(i);
    // By the callback's verdict on its slot, while the slot still holds it (it
    // is not reused before its entries are judged).
    if (m.slot >= 0) {
        const LaunchSlot& slot = queue_.slots()[std::size_t(m.slot)];
        if (LaunchSlot::generation(slot.state.load(std::memory_order_acquire)) == m.generation) {
            const auto verdict = slot.verdict.load(std::memory_order_acquire);
            if (verdict == LaunchSlot::kNoVerdict) return std::nullopt;
            return verdict == LaunchSlot::kHeard;
        }
    }
    // A return (or a slot reused, never expected): by its epoch's end.
    const auto end = judgedEnd(log_[i].epoch);
    if (!end) return std::nullopt;
    if (!*end) {
        queue_.faults.unsettled.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    return m.key < **end;
}

void LaunchControl::takeBackUnheard() {
    takeBackEntries();
    forgetHeardEnds();
    takeBackSlots();
}

void LaunchControl::takeBackEntries() {
    const Plan* plan = playback_.plan();
    const auto& entries = log_.entries();
    const auto ended =
        std::lower_bound(entries.begin(), entries.end(), playback_.epoch(),
                         [](const LaunchLogEntry& e, auto epoch) { return e.epoch < epoch; });
    std::vector<model::Id> returned;
    for (auto i = static_cast<std::size_t>(ended - entries.begin()); i-- > 0;) {
        if (log_.meta(i).settled) continue;
        const std::optional<bool> verdict = heard(i);
        if (!verdict) continue;  // not yet
        if (*verdict) {
            log_.settle(i);
            continue;
        }
        if (log_.meta(i).isReturn) returned.push_back(log_[i].track);
        log_.erase(i);
    }
    // A return comes from a plan, which the stop does not take back: the track
    // is on the arrangement when the transport goes on, so its return is logged
    // at the start of the epoch it goes on in (where an immediate
    // launch.arrangement lands then; a guess once that epoch has played), in
    // the track's own frames as its executor's ack there would be: the stream
    // less its timeline shift.
    const std::size_t kept = log_.size();
    for (const model::Id track : returned) {
        const auto placed = immediateReturn(track);
        if (!placed) continue;
        LaunchLogEntry r = returnEntry(track, *placed);
        r.runningFrame = -launchShift(plan, track);
        r.songFrame = placed->songFrame - placed->stream;
        r.version = versionOf(track);
        if (placed->stream != 0) guessReturn(r.epoch, r.songFrame);
        log_.add(r, {.isReturn = true, .key = 0});  // the epoch's first frame
    }
    log_.sort(kept);
}

void LaunchControl::forgetHeardEnds() {
    // Those no entry, dropped ack or capture still needs.
    std::uint64_t needed = std::min(judgedUpTo_, capture_.epoch());
    for (std::size_t i = 0; i < log_.size(); ++i)
        if (!log_.meta(i).settled) {
            needed = std::min(needed, log_[i].epoch);
            break;  // the first unsettled entry has the earliest epoch
        }
    for (const auto& d : ackDrops_) needed = std::min(needed, d.epoch);
    judgedEnds_.erase(judgedEnds_.begin(), judgedEnds_.lower_bound(needed));
}

void LaunchControl::takeBackSlots() {
    // Voided once every executor is done with them and has left their epoch
    // (each took back its own targets by the verdict; a renderer's late leave
    // settles later).
    for (LaunchSlot& s : queue_.slots()) {
        const std::uint64_t st = s.state.load(std::memory_order_acquire);
        if (LaunchSlot::status(st) != LaunchSlot::kApplied || !unheardApplied(s)) continue;
        if (s.verdict.load(std::memory_order_acquire) == LaunchSlot::kNoVerdict) continue;
        const ExecutorMask need = s.required.load();
        if (s.done.load(std::memory_order_acquire).contains(need) &&
            s.left.load(std::memory_order_acquire).contains(need))
            (void)voidSlot(s, st);
    }
}

bool LaunchControl::acksUnjudged() const {
    return queue_.faults.acksDropped.load(std::memory_order_relaxed) != acksDropSeen_ ||
           !ackDrops_.empty();
}

bool LaunchControl::unlogged() const {
    return acksLost_ || !ackDrops_.empty() ||
           queue_.faults.dropsUnknown.load(std::memory_order_relaxed) != dropsUnknownSeen_;
}

void LaunchControl::judgeAckDrops() {
    acksDropSeen_ = queue_.faults.acksDropped.load(std::memory_order_relaxed);
    // Conservative: any capture, an ended one too, and whatever epoch it was
    // counted in.
    if (const auto unsettled = queue_.faults.unsettled.load(std::memory_order_relaxed);
        unsettled != unsettledSeen_) {
        unsettledSeen_ = unsettled;
        capture_.launchUnsettled();
    }
    for (const Side side : {Side::Renderer, Side::Callback}) {
        LaunchQueue::AckDrop d;
        while (queue_.popAckDrop(side, d)) ackDrops_.push_back(d);
    }
    const std::uint64_t current = playback_.epoch();
    const auto wasHeard = [&](const LaunchQueue::AckDrop& d) -> std::optional<bool> {
        if (d.epoch == current) {
            if (playback_.playedStream(current) > d.frame) return true;
            return std::nullopt;
        }
        const auto end = judgedEnd(d.epoch);
        if (!end) return std::nullopt;
        return !*end || d.frame < **end;  // an end lost: as heard
    };
    bool lost = false;
    std::erase_if(ackDrops_, [&](const LaunchQueue::AckDrop& d) {
        const auto verdict = wasHeard(d);
        lost = lost || verdict.value_or(false);
        return verdict.has_value();
    });
    if (const auto unknown = queue_.faults.dropsUnknown.load(std::memory_order_relaxed);
        unknown != dropsUnknownSeen_) {
        dropsUnknownSeen_ = unknown;
        lost = true;
    }
    if (!lost) return;
    acksLost_ = true;
    capture_.launchLost();
    playback_.warn(
        "launch: a launch that was heard is missing from the log, so a capture may miss it; "
        "restart the audio before you capture again");
}

// --- Returns to the arrangement ---

std::optional<LaunchPlaced> LaunchControl::immediateReturn(model::Id track) const {
    const LaunchRequest back{track, LaunchLogEntry::Action::Arrangement, {}, {}};
    const auto placed = placer_.place(std::span(&back, 1), model::LaunchQuantize::None, 0);
    if (!placed) return std::nullopt;
    return *placed;
}

// A track returns from the launch it was playing, whatever the plan that sent it back calls it.
std::optional<std::uint64_t> LaunchControl::versionOf(model::Id track) const {
    const auto newest = log_.newest();
    const auto it = newest.find(track);
    return it == newest.end() ? std::nullopt : log_[it->second].version;
}

std::set<std::uint64_t> LaunchControl::versions() {
    std::set<std::uint64_t> out;
    auto add = [&](std::optional<std::uint64_t> version) {
        if (version) out.insert(*version);
    };
    for (const auto& [track, i] : log_.newest()) add(log_[i].version);
    for (const LaunchSlot& s : queue_.slots())
        if (LaunchSlot::status(s.state.load()) != LaunchSlot::kFree) add(s.version);
    if (const auto capture = capture_.read())
        for (const LaunchLogEntry& e : capture->launches) add(e.version);
    return out;
}

void LaunchControl::guessReturn(std::uint64_t epoch, std::int64_t song) {
    returnGuessSong_ = epoch == returnGuessEpoch_ ? std::max(returnGuessSong_, song) : song;
    returnGuessEpoch_ = epoch;
}

std::vector<model::Id> LaunchControl::tracksLosingLaunch(const Plan* plan) const {
    std::vector<model::Id> out;
    for (const auto& [track, i] : log_.newest()) {
        const LaunchLogEntry& e = log_[i];
        if (e.action == LaunchLogEntry::Action::Arrangement) continue;
        const Node* n = plan ? findNode(*plan, track) : nullptr;
        if (!n || n->players.empty() ||
            (e.action == LaunchLogEntry::Action::Clip && playerOf(*n, e.clip) < 0))
            out.push_back(track);
    }
    return out;
}

void LaunchControl::logReturn(const LaunchAck& ack) {
    const model::Id track = trackOf(ack);
    const ReturnKey key{track, ack.epoch, ack.generation};
    if (std::find(returnKeys_.begin(), returnKeys_.end(), key) != returnKeys_.end()) {
        ++returnsDuplicated_;
        return;
    }
    // A plan no executor can still use acks no more returns.
    std::erase_if(returnKeys_, [oldest = playback_.oldestPlan()](const ReturnKey& k) {
        return k.generation < oldest;
    });
    returnKeys_.push_back(key);
    // Where the song was: without a playrate it moves with the stream; under
    // one it was worked out when the plan was published (placeReturns).
    const Plan* plan = playback_.planOf(ack.generation);
    if (!plan) plan = playback_.plan();
    const auto place = std::find_if(
        returnPlaces_.begin(), returnPlaces_.end(),
        [&](const ReturnPlace& p) { return p.track == track && p.generation == ack.generation; });
    std::optional<LaunchPlaced> at;
    if (place != returnPlaces_.end() && place->epoch == ack.epoch && place->stream == ack.stream)
        at = place->placed;
    else if (plan && !plan->rateEnabled)
        at = placer_.songAt(ack.epoch, ack.stream);
    if (!at) {  // neither known: where an immediate launch.arrangement would land
        at = immediateReturn(track).value_or(LaunchPlaced{});
        at->songFrame += ack.stream - at->stream;
        guessReturn(ack.epoch, at->songFrame);
    }
    at->epoch = ack.epoch;
    at->stream = ack.stream;
    std::erase_if(returnPlaces_, [&](const ReturnPlace& p) {
        return p.track == track && p.generation <= ack.generation;
    });
    capture_.returnedByPlan();
    LaunchLogEntry entry = returnEntry(track, *at);
    entry.version = versionOf(track);
    log_.add(entry, {.isReturn = true, .key = ack.key});
}

void LaunchControl::placeReturns() {
    // A track whose newest launch the newest plan cannot play goes back to the
    // arrangement in the executors as they adopt it (carryLaunch), which they
    // ack. Under a playrate that is at the plan's hand.at: its song frame is
    // worked out now, before the song passes it.
    if (!std::exchange(acksAdded_, false) && playback_.planGeneration() == returnsPlacedFor_)
        return;
    returnsPlacedFor_ = playback_.planGeneration();
    const Plan* plan = playback_.plan();
    if (!plan || !plan->rateEnabled) return;
    for (const model::Id track : tracksLosingLaunch(plan)) {
        if (std::any_of(returnPlaces_.begin(), returnPlaces_.end(), [&](const ReturnPlace& r) {
                return r.track == track && r.generation == plan->generation;
            }))
            continue;
        // On the node's timeline, where its ack will be.
        const Node* n = findNode(*plan, track);
        const std::int64_t at = plan->hand.at - (n ? n->timelineShift : 0);
        if (auto placed =
                placer_.placeOnRate(*plan, plan->hand.epoch, at, model::LaunchQuantize::None))
            returnPlaces_.push_back({track, plan->generation, plan->hand.epoch, at, *placed});
    }
}

void LaunchControl::logLostReturns() {
    const auto dropped = queue_.faults.returnsDropped.load(std::memory_order_relaxed);
    if (dropped == returnsDropSeen_) return;
    returnsDropSeen_ = dropped;
    capture_.returnedByPlan();
    const Plan* plan = playback_.plan();
    const std::size_t logged = log_.size();
    for (const model::Id track : tracksLosingLaunch(plan)) {
        const auto placed = immediateReturn(track);
        if (!placed) continue;
        LaunchLogEntry r = returnEntry(track, *placed);
        r.version = versionOf(track);
        log_.add(r, {.isReturn = true, .key = r.runningFrame + launchShift(plan, track)});
        guessReturn(r.epoch, r.songFrame);
    }
    log_.sort(logged);
    playback_.warn(
        "launch: it is not known exactly where a track went back to the arrangement; a capture "
        "running now has it a little later than it was heard");
}

// --- Service, and placing again ---

void LaunchControl::service() {
    readAcks();
    takeBackUnheard();
    if (const auto n = queue_.faults.undoLost.load(std::memory_order_relaxed); n != undoLostSeen_) {
        undoLostSeen_ = n;
        playback_.warn(
            "launch: too many launches of one track were waiting when playback stopped or "
            "moved; the oldest stays switched on");
    }
    capture_.service();
    placeReturns();
    judgeAckDrops();
    logLostReturns();
    dropUnplayable();
    placeAgain();
    capture_.place();
}

void LaunchControl::dropUnplayable() {
    const Plan* plan = playback_.plan();
    for (LaunchSlot& s : queue_.slots()) {
        std::uint64_t st = s.state.load(std::memory_order_acquire);
        if (!LaunchSlot::waiting(st)) continue;
        const LaunchRequest& r = s.request;
        const Node* n = plan ? findNode(*plan, r.track) : nullptr;
        if (n && !n->players.empty() &&
            (r.action != LaunchLogEntry::Action::Clip || playerOf(*n, r.clip) >= 0))
            continue;
        const std::uint64_t again = s.againEpoch.exchange(UINT64_MAX);  // not held for
        if (!s.state.compare_exchange_strong(st, LaunchSlot::next(st, LaunchSlot::kFree))) {
            s.againEpoch.store(again);  // an executor applied it
            continue;
        }
        if (LaunchSlot::undecided(st)) queue_.dropQueued();
        playback_.warn("launch: " + r.track.str() +
                       "'s queued launch was dropped: the edit left nothing to play");
    }
}

void LaunchControl::placeAgain() {
    // Those that missed or were placed in an epoch that has ended, the tracks
    // that were launched together at one frame, in the order they were placed
    // (epoch, then switch frame): a later launch taken back with an earlier one
    // on its track replaces it again, as it did when it was published.
    std::array<LaunchSlot*, LaunchQueue::kSlots> order;
    auto end = order.begin();
    for (LaunchSlot& s : queue_.slots())
        if (LaunchSlot::waiting(s.state.load())) *end++ = &s;
    std::stable_sort(order.begin(), end, [](const LaunchSlot* a, const LaunchSlot* b) {
        const auto ea = a->epoch.load(), eb = b->epoch.load();
        return ea != eb ? ea < eb : a->target.load() < b->target.load();
    });
    // Placing one held launch can let the renderer advance before the next slot
    // is reached: every first attempt works from the same clock.
    std::optional<LaunchPlacer::Clock> clock;
    if (end != order.begin()) clock = placer_.clock();
    for (auto it = order.begin(); it != end;) {
        const auto rest = std::stable_partition(
            it, end,
            [launch = (*it)->together](const LaunchSlot* s) { return s->together == launch; });
        placeAgain(Slots(it, rest), clock ? &*clock : nullptr);
        it = rest;
    }
    // A renderer holding for a launch placed again, dropped or replaced here
    // looks again.
    playback_.wakeRenderer();
}

void LaunchControl::placeAgain(Slots together, const LaunchPlacer::Clock* clock) {
    // Once it is known of each whether it was heard: one that was not joins the
    // others then, and where it was the executor that plays the others may still
    // come to their frame.
    const std::uint64_t launch = together.front()->together;
    if (std::ranges::any_of(queue_.slots(), [&](const LaunchSlot& s) {
            return s.together == launch && unheardApplied(s) && !replaced(s);
        }))
        return;
    std::vector<LaunchSlot*> slots;
    std::vector<LaunchRequest> requests;
    const Plan* plan = playback_.plan();
    for (LaunchSlot* s : together) {
        std::uint64_t st = s->state.load(std::memory_order_acquire);
        const bool ended = s->epoch.load() != placer_.epoch();
        // A committed launch of an ended epoch that nothing has switched yet is
        // voided here, against an executor applying it there.
        if (LaunchSlot::status(st) == LaunchSlot::kCommitted && ended) {
            (void)voidSlot(*s, st);
            st = s->state.load(std::memory_order_acquire);
        }
        const auto status = LaunchSlot::status(st);
        if (status != LaunchSlot::kMissed && status != LaunchSlot::kVoided) continue;
        if (replaced(*s)) {
            freeSlot(*s, st);
            continue;
        }
        if (const auto refusal = plan ? refused(*plan, s->request) : std::nullopt) {
            // Its track can no longer play it.
            freeSlot(*s, st);
            playback_.warn("launch: " + s->request.track.str() + ": " + refusal->message);
            continue;
        }
        slots.push_back(s);
        requests.push_back(s->request);
    }
    if (slots.empty()) return;
    const auto placed = queue(requests, slots.front()->quantize, slots, clock);
    if (placed || placed.error().code == "launch.later") return;  // or at the next service
    for (LaunchSlot* s : slots) {
        freeSlot(*s, s->state.load());
        playback_.warn("launch: " + s->request.track.str() + ": " + placed.error().message);
    }
}

void LaunchControl::placeForPlay(std::uint64_t epoch, std::int64_t pos) {
    placer_.begin(epoch, pos, false);
    takeBackUnheard();
    placeAgain();
    placer_.end();
}

void LaunchControl::placeForRelocation(std::uint64_t epoch, std::int64_t pos) {
    const Plan* plan = playback_.plan();
    if (!playback_.playRequested() || !plan) return;  // stopped: placeForPlay
    readAcks();
    const std::uint64_t ending = playback_.epoch();
    placer_.begin(epoch, pos, true);
    // One not applied yet is placed again at the next service: if a newer
    // launch replaces it first, it is never heard. One taken back at an earlier
    // relocation and still waiting is worked out again for this epoch.
    // But not where another track of its launch was applied: those are placed at
    // one frame.
    const auto goesBack = [&](const LaunchSlot& s) {
        return LaunchSlot::status(s.state.load()) == LaunchSlot::kApplied &&
               (s.againEpoch.load(std::memory_order_relaxed) == ending ||
                appliedAhead(s, ending, plan));
    };
    std::vector<std::uint64_t> launches;
    for (LaunchSlot& s : queue_.slots()) {
        if (replaced(s) || !goesBack(s)) continue;
        if (s.againEpoch.load(std::memory_order_relaxed) == ending &&
            s.verdict.load(std::memory_order_acquire) == LaunchSlot::kHeard)
            s.cancelAgain();
        else if (std::ranges::find(launches, s.together) == launches.end())
            launches.push_back(s.together);
    }
    for (const std::uint64_t launch : launches) {
        std::vector<LaunchSlot*> slots;
        std::vector<LaunchRequest> requests;
        for (LaunchSlot& s : queue_.slots()) {
            if (s.together != launch || replaced(s) ||
                !(LaunchSlot::waiting(s.state.load()) || goesBack(s)))
                continue;
            slots.push_back(&s);
            requests.push_back(s.request);
        }
        if (slots.empty()) continue;
        const auto placed = placer_.place(requests, slots.front()->quantize, besideBars(epoch));
        for (LaunchSlot* s : slots) {
            if (!placed) {  // placed again later, by the usual rule
                s->cancelAgain();
                continue;
            }
            s->again = *placed;
            s->againWhy = LaunchSlot::Again::Frame;
            s->againAt.store(placed->stream, std::memory_order_relaxed);
            s->againEpoch.store(epoch, std::memory_order_release);
        }
    }
    placer_.end();
}

void LaunchControl::relocateUnplaced() {
    const Plan* plan = playback_.plan();
    if (!playback_.playRequested() || !plan) return;
    const std::uint64_t ending = playback_.epoch();
    for (LaunchSlot& s : queue_.slots()) {
        if (LaunchSlot::status(s.state.load()) != LaunchSlot::kApplied) continue;
        const bool waits = s.againEpoch.load(std::memory_order_relaxed) == ending;
        if (!waits && !appliedAhead(s, ending, plan)) continue;
        // (A frame worked out for the epoch this ends: kept as the boundary.)
        s.queuedAnchor =
            waits ? s.again.anchorSample : s.anchorSample.load(std::memory_order_relaxed);
        s.cancelAgain();
        s.againWhy = LaunchSlot::Again::NoFrame;
    }
}

bool LaunchControl::voidPastLoopEnds(const LaunchPlacer::Clock& now, const LoopRange& before,
                                     const LoopRange& after) {
    readAcks();
    bool all = true;
    for (LaunchSlot& s : queue_.slots()) {
        const std::uint64_t st = s.state.load(std::memory_order_acquire);
        if (!LaunchSlot::undecided(st) || s.epoch.load() != now.epoch) continue;
        const std::int64_t reached = now.pos + s.target.load() - now.stream + 1;
        if (before.endsWithin(now.pos, reached) || after.endsWithin(now.pos, reached))
            all &= voidSlot(s, st);
    }
    return all;
}

void LaunchControl::songMovedBack(std::uint64_t epoch, std::int64_t by) {
    if (by == 0) return;
    readAcks();  // those not in the log yet take it from their slots
    log_.songMovedBack(epoch, by);
    for (LaunchSlot& s : queue_.slots())
        if (s.epoch.load() == epoch) s.songBehind += by;
    capture_.songMovedBack(epoch, by);
    if (returnGuessEpoch_ == epoch) returnGuessSong_ -= by;
}

void LaunchControl::voidOldTrajectory(const Plan& plan) {
    RateControls controls;
    controls.enabled = plan.rateEnabled;
    if (plan.rateEnabled) {
        controls.sync = plan.syncRate;
        controls.scalar = plan.requestedScalar;
        for (const auto& pt : plan.timelines[0]->points()) {
            controls.points.push_back(pt.sample);
            controls.points.push_back(pt.value);
        }
    }
    // The same controls end a knob's glide under way where the converters change
    // (a transition from the rate reached).
    const auto& clock = plan.rateControl[0].clock;
    const bool cutsGlide =
        plan.rateControlsChanged && controls.points.empty() && clock.from != clock.target;
    if (controls == rateControls_ && !cutsGlide) return;
    rateControls_ = std::move(controls);
    voidFrom(plan.hand.at);
}

void LaunchControl::voidFrom(std::int64_t stream) {
    const std::uint64_t epoch = playback_.epoch();
    for (LaunchSlot& s : queue_.slots()) {
        const std::uint64_t st = s.state.load(std::memory_order_acquire);
        if (LaunchSlot::undecided(st) && s.epoch.load() == epoch && s.target.load() >= stream)
            (void)voidSlot(s, st);
    }
}

void LaunchControl::voidMoved(const LaunchRetime& retime, const Plan& plan) {
    const std::uint64_t epoch = playback_.epoch();
    for (LaunchSlot& s : queue_.slots()) {
        const std::uint64_t st = s.state.load(std::memory_order_acquire);
        if (LaunchSlot::undecided(st) && s.epoch.load() == epoch &&
            s.quantize != model::LaunchQuantize::None &&
            !(plan.rateEnabled && s.target.load() < plan.hand.at) &&
            retime.sampleOf(s.anchorBeat.load() + retime.shift()) != s.anchorSample.load())
            (void)voidSlot(s, st);
    }
}

double LaunchControl::besideBars(std::uint64_t epoch) const {
    if (log_.retimes().empty()) return 0;
    for (const auto& [track, i] : log_.newest())
        if (log_[i].action == LaunchLogEntry::Action::Clip) return log_.shiftIn(epoch, i);
    return 0;
}

void LaunchControl::scalarMoved(double scalar, std::int64_t device) {
    rateControls_.scalar = scalar;
    if (const auto origin = placer_.deviceOrigin(playback_.epoch())) voidFrom(device - *origin);
}

// --- What plays ---

std::vector<LaunchPending> LaunchControl::pending() const {
    std::vector<LaunchPending> out;
    for (const LaunchSlot& s : queue_.slots()) {
        // One applied is listed only when it is to be taken back. (One that an
        // executor has yet to switch is not: the renderer holds before a launch
        // it has targets of, and the callback plays only what it rendered, so
        // none is heard first; one on the callback's targets alone plays at
        // once.)
        if (!LaunchSlot::waiting(s.state.load(std::memory_order_acquire)) && !unheardApplied(s))
            continue;
        if (!replaced(s)) out.push_back(pendingIn(s));
    }
    return out;
}

LaunchPending LaunchControl::pendingIn(const LaunchSlot& s) {
    LaunchPending p;
    p.request = s.request;
    const auto status = LaunchSlot::status(s.state.load(std::memory_order_acquire));
    p.placed.placing = status == LaunchSlot::kMissed || status == LaunchSlot::kVoided;
    p.placed.epoch = s.epoch.load(std::memory_order_relaxed);
    p.placed.stream = s.target.load(std::memory_order_relaxed);
    p.placed.anchorSample = s.anchorSample.load(std::memory_order_relaxed);
    p.placed.anchorBeat = s.anchorBeat.load(std::memory_order_relaxed);
    p.placed.songFrame = s.song();
    return p;
}

bool LaunchControl::takenUnlogged(std::size_t slot, std::uint64_t epoch, const Plan* plan) const {
    const LaunchSlot& s = queue_.slots()[slot];
    const auto st = s.state.load(std::memory_order_acquire);
    if (LaunchSlot::status(st) != LaunchSlot::kApplied || !appliedAhead(s, epoch, plan))
        return false;
    for (std::size_t i = log_.size(); i-- > 0;)
        if (const LaunchLog::Meta& m = log_.meta(i);
            m.slot == static_cast<int>(slot) && m.generation == LaunchSlot::generation(st))
            return false;
    return !replaced(s);
}

const LaunchLogEntry* LaunchControl::newestHeard(model::Id track, std::int64_t played,
                                                 std::optional<LaunchPending>& unheard) const {
    const std::uint64_t epoch = playback_.epoch();
    for (std::size_t i = log_.size(); i-- > 0;) {
        const LaunchLogEntry& e = log_[i];
        if (e.track != track) continue;
        // By the entry's own key in the running epoch. In an ended one, once
        // judged heard it stays so, and one whose end was lost is not.
        const LaunchLog::Meta& m = log_.meta(i);
        const bool notHeard =
            e.epoch == epoch ? m.key > played : !m.settled && !heard(i).value_or(true);
        if (!notHeard) return &e;
        if (!unheard)
            unheard =
                LaunchPending{{e.track, e.action, e.clip, e.scene},
                              {e.epoch, e.runningFrame, e.anchorSample, e.anchorBeat, e.songFrame}};
    }
    return nullptr;
}

LaunchLogEntry LaunchControl::playedIn(std::uint64_t epoch, const LaunchLogEntry& e) const {
    return log_.playedIn(epoch, static_cast<std::size_t>(&e - log_.entries().data()));
}

bool LaunchControl::movedBy(const LaunchRetime& retime) {
    const auto moves = [&](std::int64_t sample, double beat) {
        return retime.sampleOf(beat) != sample;
    };
    readAcks();
    for (const LaunchPending& p : pending())
        if (moves(p.placed.anchorSample, p.placed.anchorBeat)) return true;
    // Notes are read by the beat, and audio at its own speed plays on: only audio that was
    // stretched is read by a sample that the tempo has moved.
    const model::Session* session = playback_.session();
    for (const auto& [track, newest] : log_.newest()) {
        const LaunchLogEntry* heard = playing(track);
        if (!heard || heard->action != LaunchLogEntry::Action::Clip || !session) continue;
        const auto* clip = session->clips.find(heard->clip);
        if (!clip || clip->kind != model::ClipKind::Audio || retime.playsOn(heard->clip)) continue;
        const LaunchLogEntry e = playedIn(playback_.epoch(), *heard);
        if (moves(e.anchorSample, e.anchorBeat)) return true;
    }
    return false;
}

const LaunchLogEntry* LaunchControl::playing(model::Id track) const {
    std::optional<LaunchPending> unheard;
    return newestHeard(track, playback_.playedStream(playback_.epoch()), unheard);
}

void LaunchControl::giveFeeds(Plan& plan) {
    readAcks();
    for (Node& n : plan.nodes) {
        if (!n.rack) continue;
        for (NotesFeed& feed : n.rack->notes) {
            const LaunchLogEntry* const heard = feed.follows ? playing(*feed.source) : nullptr;
            if (!heard) continue;
            const auto& meta = log_.meta(static_cast<std::size_t>(heard - log_.entries().data()));
            feed.heardEpoch = heard->epoch;
            // (A launch at the frame of a return came after it.)
            feed.heardStream = heard->runningFrame - (meta.isReturn ? 1 : 0);
            const auto kind = launchKind(heard->action);
            const int player = kind == LaunchState::Kind::Clip ? playerOf(feed, heard->clip) : -1;
            if (kind == LaunchState::Kind::Clip && player < 0) continue;  // gone with this edit
            feed.launch.kind = kind;
            feed.launch.player = player;
            feed.launch.anchorSample = heard->anchorSample;
            feed.launch.anchorBeat = heard->anchorBeat;
            feed.launch.tempo = meta.tempo;
            feed.launch.unanchored = true;
        }
    }
}

std::vector<LaunchControl::Start> LaunchControl::startsWith(model::Id track,
                                                            std::int64_t pos) const {
    using Action = LaunchLogEntry::Action;
    using detail::StartsAs;
    std::vector<Start> out;
    StartsAs before = StartsAs::Going;
    // While playing, a waiting launch is placed at a boundary after the seek.
    if (!playback_.playRequested())
        for (const LaunchPending& p : pending())
            if (p.request.track == track) {
                before = StartsAs::Ending;
                if (p.request.action == Action::Clip)
                    out.push_back({p.request.clip, pos, StartsAs::Launched});
                break;
            }
    if (const LaunchLogEntry* now = playing(track); now && now->action == Action::Clip)
        out.push_back({now->clip, playedIn(playback_.epoch() + 1, *now).anchorSample, before});
    return out;
}

std::vector<TrackLaunch> LaunchControl::state() const {
    std::vector<TrackLaunch> out;
    const Plan* plan = playback_.plan();
    const model::Session* session = playback_.session();
    if (!plan || !session) return out;
    const TransportState t = playback_.transport();
    const std::uint64_t epoch = playback_.epoch();
    const std::int64_t played = playback_.playedStream(epoch);
    const double rate = playback_.sampleRate();
    const double beat = session->timeMap->beatAt(t.seconds);
    auto queued = pending();
    // One that an executor has just taken stays queued until the log has it.
    for (std::size_t k = 0; k < queue_.slots().size(); ++k)
        if (takenUnlogged(k, epoch, plan))
            queued.insert(queued.begin(), pendingIn(queue_.slots()[k]));
    for (const Node& n : plan->nodes) {
        if (n.players.empty()) continue;
        TrackLaunch tl;
        tl.track = n.id;
        // The newest heard entry (a return included); a newer one not heard yet
        // is what it has queued. A clip the plan lacks is not played: the
        // arrangement, until its executor's return is logged.
        const LaunchLogEntry* heard = newestHeard(n.id, played, tl.queued);
        for (const LaunchPending& q : queued)
            if (q.request.track == n.id) tl.queued = q;  // newer than any applied
        if (heard && heard->action == LaunchLogEntry::Action::Stop)
            tl.plays = TrackLaunch::Plays::Stopped;
        const int playing =
            heard && heard->action == LaunchLogEntry::Action::Clip ? playerOf(n, heard->clip) : -1;
        if (playing >= 0) {
            const ClipPlayer& pl = n.players[static_cast<std::size_t>(playing)];
            tl.clip = heard->clip;
            tl.plays = TrackLaunch::Plays::Clip;
            const double since =
                pl.midi ? beat - playedIn(epoch, *heard).anchorBeat
                        : double(t.sample - playedIn(epoch, *heard).anchorSample) / rate;
            const double period = pl.midi ? pl.periodBeats : double(pl.periodFrames) / rate;
            if (pl.once && (since < 0 || since >= period))
                tl.plays = TrackLaunch::Plays::Held;
            else if (period > 0)
                tl.position = since - std::floor(since / period) * period;
        }
        // What its clip follows by: the one it plays, else the one queued.
        int shown = playing;
        if (shown < 0 && tl.queued && tl.queued->request.action == LaunchLogEntry::Action::Clip)
            shown = playerOf(n, tl.queued->request.clip);
        if (shown >= 0) {
            const ClipPlayer& pl = n.players[static_cast<std::size_t>(shown)];
            tl.followed = followedBy(pl);
            tl.followBudget = pl.followBudget;
        }
        out.push_back(std::move(tl));
    }
    return out;
}

std::optional<ClipFollowed> LaunchControl::followed(model::Id track, model::Id clip) const {
    const Plan* plan = playback_.plan();
    const Node* n = plan ? findNode(*plan, track) : nullptr;
    const int k = n ? playerOf(*n, clip) : -1;
    if (k < 0) return std::nullopt;
    const ClipPlayer& pl = n->players[static_cast<std::size_t>(k)];
    return ClipFollowed{followedBy(pl), pl.followBudget};
}

}  // namespace supple::engine::detail
