// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/launch_queue.h"

#include <algorithm>
#include <utility>

#include "launcher/clip_launch.h"
#include "playback/plan.h"
#include "rack/rack_process.h"

namespace supple::engine::detail {

namespace {

// A launch's targets in `p` that an executor class runs: its track's channel,
// when it has clips, and each rack Notes feed that follows the track.
template <class F>
void forEachTarget(Plan& p, NodeClass cls, model::Id track, F&& f) SUPPLE_RT {
    for (Node& n : p.nodes) {
        if (!inClass(cls, n.live)) continue;
        if (n.id == track && !n.players.empty()) f(n, static_cast<NotesFeed*>(nullptr));
        if (n.rack)
            for (NotesFeed& feed : n.rack->notes)
                if (feed.follows && feed.source == track) f(n, &feed);
    }
}

model::Id trackOf(const LaunchSlot& s) SUPPLE_RT {
    return {model::Kind::Track,
            static_cast<std::uint32_t>(s.track.load(std::memory_order_relaxed))};
}

ExecutorMask executorMask(NodeClass cls, Side side) SUPPLE_RT {
    return cls == NodeClass::All ? kBothBits : side == Side::Renderer ? kRendererBit : kLiveBit;
}

}  // namespace

// A slot's fields as one reading of its state found them. What an executor
// decides by them holds only if its compare-and-swap on `state` succeeds.
struct LaunchQueue::SlotView {
    std::uint64_t state, status, epoch, launch;
    model::Id track, clip;
    std::uint64_t scene;
    LaunchLogEntry::Action action;
    LaunchState::Kind kind;
    std::int64_t target, anchorSample, songFrame;
    double anchorBeat;
    LaunchTempo tempo;

    SlotView(const LaunchSlot& s, std::uint64_t read) SUPPLE_RT
        : state(read),
          status(LaunchSlot::status(read)),
          epoch(s.epoch.load(std::memory_order_relaxed)),
          launch(s.launch.load(std::memory_order_relaxed)),
          track(trackOf(s)),
          clip{model::Kind::Clip,
               static_cast<std::uint32_t>(s.clip.load(std::memory_order_relaxed))},
          scene(s.scene.load(std::memory_order_relaxed)),
          action(static_cast<LaunchLogEntry::Action>(s.action.load(std::memory_order_relaxed))),
          kind(launchKind(action)),
          target(s.target.load(std::memory_order_relaxed)),
          anchorSample(s.anchorSample.load(std::memory_order_relaxed)),
          songFrame(s.songFrame.load(std::memory_order_relaxed)),
          anchorBeat(s.anchorBeat.load(std::memory_order_relaxed)),
          tempo{epoch, s.retimes.load(std::memory_order_relaxed),
                s.shift.load(std::memory_order_relaxed)} {}

    int playerIn(const Node& n) const SUPPLE_RT {
        return kind == LaunchState::Kind::Clip ? playerOf(n, clip) : -1;
    }
    // A plan without the clip, only while an edit that removed it reaches an
    // executor.
    template <class Target>  // a node or a feed
    bool lackedBy(const Target& n) const SUPPLE_RT {
        return kind == LaunchState::Kind::Clip && playerOf(n, clip) < 0;
    }
    LaunchAction on(const Node& n) const SUPPLE_RT {
        return {kind, playerIn(n), anchorSample, anchorBeat};
    }
    // As `p` plays it on its own frame.
    SlotView in(const Plan& p) const SUPPLE_RT {
        SlotView v = *this;
        if (v.tempo.retimes > p.retimes.size()) {
            // Placed in a tempo that is on its way here: it moves with it as what plays does.
            const double beat = p.timeMap->beatAt(double(v.anchorSample) / p.rate);
            v.tempo.shift -= v.anchorBeat - beat;
            v.tempo.retimes = p.retimes.size();
            v.anchorBeat = beat;
        }
        placeInTempo(p.retimes, v.anchorSample, v.anchorBeat, v.tempo);
        return v;
    }
    // Its frames on one of its targets, switching at stream frame `stream`. A
    // Notes feed has no early half.
    SwitchFrames frames(const Node& n, const NotesFeed* feed, std::int64_t stream) const SUPPLE_RT {
        const std::int64_t at = stream + n.timelineShift;
        return feed ? SwitchFrames{at} : switchFrames(n, kind, playerIn(n), at);
    }
};

// One executor's look at the queue, for the block of `cls` in `p` that starts
// at `stream` of `epoch`.
struct LaunchQueue::Pass {
    Plan& p;
    NodeClass cls;
    Side side;
    ExecutorMask mine;
    std::uint64_t epoch;
    std::int64_t stream;
    std::int64_t end;  // no other plan comes to it before this frame
    LastPass before;   // its look before this one
    // A look again at the same stream (a block that did not advance) has
    // switched what was due there already.
    bool repeats() const SUPPLE_RT {
        return before.valid && before.epoch == epoch && before.stream == stream;
    }
};

std::int64_t launchShift(const Plan* plan, model::Id track) SUPPLE_RT {
    if (!plan) return 0;
    for (const Node& n : plan->nodes)
        if (n.id == track && !n.players.empty()) return n.timelineShift;
    return 0;
}

std::int64_t slotKey(const LaunchSlot& s, const Plan* plan) SUPPLE_RT {
    if (const std::int64_t key = s.key.load(std::memory_order_acquire); key != INT64_MIN)
        return key;
    return s.target.load(std::memory_order_relaxed) + launchShift(plan, trackOf(s));
}

// --- Applying launches ----------------------------------------------------------

std::uint32_t LaunchQueue::switchesAt(Plan& p, NodeClass cls, std::uint64_t epoch,
                                      std::int64_t stream, std::uint32_t k, Side side) SUPPLE_RT {
    const ExecutorMask mine = executorMask(cls, side);
    // The horizon before the queue (sequentially consistent): the main thread
    // publishes a slot, then reads this; so either it sees how far this block
    // may go, or this executor sees the slot.
    StoredHorizon& horizon = horizon_[side];
    if (horizon.epoch.load(std::memory_order_relaxed) != epoch) {
        horizon.end.store(stream);  // no end of the epoch before is ever taken for one of this
        horizon.epoch.store(epoch);
        testHooks.epochStored();
    }
    horizon.end.store(stream + k);
    // While the renderer's leave is pending nothing applies and nothing is
    // taken back, and the block does not count as looked at.
    if (side == Side::Renderer && pending() && !settleLeave(p, epoch, stream)) {
        if (unswitchedBefore(p, epoch, stream + k)) return 0;
        renderPending(epoch);
        return k;
    }
    const Pass pass{p,     cls,    side,       mine,
                    epoch, stream, stream + k, std::exchange(last_[side], {epoch, stream, true})};
    if (queued_.load() == 0) return k;
    std::int64_t soonest = INT64_MAX;
    for (LaunchSlot& slot : *slots_) {
        const std::uint64_t st = slot.state.load();
        const std::uint64_t was = LaunchSlot::status(st);
        if (was != LaunchSlot::kPending && was != LaunchSlot::kCommitted &&
            was != LaunchSlot::kApplied)
            continue;
        if (was == LaunchSlot::kApplied && slot.done.load(std::memory_order_acquire).contains(mine))
            continue;
        soonest = std::min(soonest, actOn(slot, SlotView(slot, st), pass));
    }
    if (soonest != INT64_MAX)
        k = static_cast<std::uint32_t>(std::min<std::int64_t>(k, soonest - stream));
    return k;
}

LaunchSlot* LaunchQueue::missedBy(const Node& n, const NotesFeed& feed, const Pass& x) SUPPLE_RT {
    LaunchSlot* first = nullptr;
    auto since = std::pair{feed.heardEpoch, feed.heardStream};
    auto best = std::pair{UINT64_MAX, INT64_MAX};
    for (LaunchSlot& slot : *slots_) {
        const std::uint64_t st = slot.state.load();
        if (LaunchSlot::status(st) != LaunchSlot::kApplied) continue;
        const std::pair at{slot.epoch.load(std::memory_order_relaxed),
                           slot.target.load(std::memory_order_relaxed)};
        if (trackOf(slot) != *feed.source || at <= since || at >= best || at.first > x.epoch)
            continue;
        // One of an epoch before, unless it was heard there, is placed again.
        if (at.first < x.epoch &&
            slot.verdict.load(std::memory_order_acquire) != LaunchSlot::kHeard)
            continue;
        // One whose frame here is still to come switches there.
        const std::int64_t frame = at.second + n.timelineShift;
        const bool looked =
            x.before.valid && x.before.epoch == x.epoch && x.before.stream >= x.stream;
        if (at.first == x.epoch && (frame > x.stream || (frame == x.stream && !looked)) &&
            !slot.done.load(std::memory_order_acquire).contains(x.mine))
            continue;
        if (slot.state.load() != st) continue;  // written anew meanwhile: that comes to it
        best = at;
        first = &slot;
    }
    return first;
}

void LaunchQueue::joinFeeds(Plan& p, NodeClass cls, std::uint64_t epoch, std::int64_t stream,
                            std::int64_t wrappedAt, Side side) SUPPLE_RT {
    const Pass x{p, cls, side, executorMask(cls, side), epoch, stream, stream, last_[side]};
    for (Node& n : p.nodes) {
        if (!n.rack || !inClass(cls, n.live)) continue;
        for (std::size_t f = 0; f < n.rack->notes.size(); ++f) {
            NotesFeed& feed = n.rack->notes[f];
            if (!std::exchange(feed.joins, false)) continue;
            LaunchState& L = feed.launch;
            while (LaunchSlot* const slot = missedBy(n, feed, x)) {
                const SlotView v = SlotView(*slot, slot->state.load()).in(p);
                if (v.epoch == epoch)
                    (void)noteUndo(*slot, n, static_cast<int>(f), slotKey(*slot, &p), x);
                applyFeedLaunch(feed, v.kind, v.clip, v.anchorSample, v.anchorBeat);
                if (v.lackedBy(feed)) L = LaunchState{};
                L.tempo = v.tempo;
                L.unanchored = v.epoch != epoch || v.target + n.timelineShift <= stream;
                feed.heardEpoch = v.epoch;
                feed.heardStream = v.target;
            }
            if (L.kind == LaunchState::Kind::Clip && L.player >= 0 && feed.heardEpoch == epoch &&
                feed.heardStream < wrappedAt &&
                feed.players[static_cast<std::size_t>(L.player)].once) {
                L.kind = LaunchState::Kind::Held;  // as launchWrapped
                L.player = -1;
            }
            retimeLaunch(n, p);
            feed.releaseHeld = feed.chasing.due = true;
            feed.launchFresh = false;
        }
    }
}

std::int64_t LaunchQueue::actOn(LaunchSlot& slot, const SlotView& v, const Pass& x) SUPPLE_RT {
    if (v.epoch != x.epoch) {
        // Applied in an epoch this executor has left, or never ran: what it had
        // not switched there switches now. Else the main thread places it again.
        if (v.status == LaunchSlot::kApplied && v.epoch < x.epoch) switchInherited(slot, v, x);
        return INT64_MAX;
    }
    bool any = false, passed = false, due = false, lacking = false, allPassed = true;
    std::int64_t first = INT64_MAX, after = INT64_MAX;
    forEachTarget(x.p, x.cls, v.track, [&](Node& n, NotesFeed* feed) {
        const SwitchFrames f = v.frames(n, feed, v.target);
        any = true;
        if (f.at >= x.stream) allPassed = false;
        first = std::min(first, f.first());
        if (f.first() < x.stream) passed = true;
        if (f.dueAt(x.stream)) {
            due = true;
            lacking = lacking || (!feed && v.lackedBy(n));
        }
        after = std::min(after, f.after(x.stream));
    });
    if (!any) {
        // Nothing of it runs here, unless an edit brings a Notes feed to the track before its
        // frame.
        if (v.status == LaunchSlot::kApplied && v.target < x.end) done(slot, x.mine);
        return INT64_MAX;
    }
    // Applied by the other executor while this one passed its frames without
    // looking: switched now, at this block, as a relocation switches, so no
    // target of it is left behind.
    if (v.status == LaunchSlot::kApplied && allPassed && !due) {
        switchTargets(slot, v, x, true, [&](std::int64_t at) { return at < x.stream; });
        done(slot, x.mine);
        passedPending();
        return INT64_MAX;
    }
    if (v.status != LaunchSlot::kApplied) {
        if (!passed && !due) return first;
        std::uint64_t st = v.state;
        // Decided while this executor looked at it: the launch counts on its
        // being taken here.
        const auto takeHere = [&]() SUPPLE_RT -> std::int64_t {
            const bool taken = st == LaunchSlot::with(v.state, LaunchSlot::kCommitted) ||
                               st == LaunchSlot::with(v.state, LaunchSlot::kApplied);
            return taken ? actOn(slot, SlotView(slot, st), x) : INT64_MAX;
        };
        const auto giveUp = [&](std::uint64_t to, bool late, LaunchFaults::PlayStartMiss path)
                                SUPPLE_RT -> std::int64_t {
            if (slot.state.compare_exchange_strong(st, LaunchSlot::with(st, to))) {
                queued_.fetch_sub(1, std::memory_order_acq_rel);
                if (late && slot.playStart.load(std::memory_order_relaxed)) playStartMissed(path);
                notifyMain();
                return INT64_MAX;
            }
            return takeHere();
        };
        if (v.status == LaunchSlot::kPending) {
            testHooks.pendingMet();
            // Undecided at a frame of its: never taken there, nor on its other tracks.
            if (!decide(v.launch, false))
                return giveUp(LaunchSlot::kMissed, true,
                              LaunchFaults::PlayStartMiss::PassedPending);
            // Taken, and the main thread is about to commit it.
            const std::uint64_t committed = LaunchSlot::with(st, LaunchSlot::kCommitted);
            if (slot.state.compare_exchange_strong(st, committed)) st = committed;
            return takeHere();
        }
        // Past a frame (the horizons rule it out), or the track's plan lacks the
        // clip: voided before anything switched, placed again.
        if (passed || lacking)
            return giveUp(LaunchSlot::kVoided, passed,
                          LaunchFaults::PlayStartMiss::PassedCommitted);
        // The first target to switch decides for all of them.
        if (!slot.state.compare_exchange_strong(st, LaunchSlot::with(st, LaunchSlot::kApplied)) &&
            LaunchSlot::status(st) != LaunchSlot::kApplied)
            return INT64_MAX;  // voided, or rewritten
    }
    if (due && !x.repeats()) {
        const SlotView here = v.in(x.p);
        reachEarly(slot, here, x);
        switchTargets(slot, here, x, false, [&](std::int64_t at) { return at == x.stream; });
    }
    if (after == INT64_MAX) done(slot, x.mine);
    return after;
}

void LaunchQueue::switchInherited(LaunchSlot& slot, const SlotView& v, const Pass& x) SUPPLE_RT {
    // By the verdict the callback wrote as it left that epoch; the renderer,
    // ahead of it, waits for one. Not heard: this executor took back what it
    // had applied, and the main thread places it again.
    const std::uint8_t verdict = slot.verdict.load(std::memory_order_acquire);
    if (verdict == LaunchSlot::kNoVerdict && x.side == Side::Renderer) return;
    if (verdict == LaunchSlot::kHeard) {
        const bool ran = x.before.valid && x.before.epoch == v.epoch;
        switchTargets(slot, v, x, true,
                      [&](std::int64_t at) { return !ran || at > x.before.stream; });
    }
    done(slot, x.mine);
}

void LaunchQueue::reachEarly(LaunchSlot& slot, const SlotView& v, const Pass& x) SUPPLE_RT {
    // The first executor to apply it sets the key all record.
    std::int64_t key = slotKey(slot, &x.p), unset = INT64_MIN;
    if (!slot.key.compare_exchange_strong(unset, key, std::memory_order_acq_rel)) key = unset;
    forEachTarget(x.p, x.cls, v.track, [&](Node& n, NotesFeed* feed) {
        if (feed || v.lackedBy(n)) return;
        const SwitchFrames f = v.frames(n, feed, v.target);
        const bool chain = f.chain == x.stream, warm = f.warm == x.stream;
        if (!chain && !warm) return;
        if (LaunchUndo* undo = noteUndo(slot, n, -1, key, x)) undo->early = true;
        const LaunchAction a = v.on(n);
        if (chain) prelaunch(n, a, key);
        if (warm) prewarm(n, a, v.target, key);
    });
}

template <class When>
void LaunchQueue::switchTargets(LaunchSlot& slot, const SlotView& v, const Pass& x, bool relocated,
                                When&& when) SUPPLE_RT {
    if (const std::int64_t at = v.target + launchShift(&x.p, v.track); !relocated && when(at))
        settleKey(slot, at);
    const std::int64_t key = slotKey(slot, &x.p);
    // A relocation's record is judged by where it applied in this epoch.
    const std::int64_t recordKey = relocated ? x.stream : key;
    forEachTarget(x.p, x.cls, v.track, [&](Node& n, NotesFeed* feed) {
        if (!when(v.target + n.timelineShift)) return;
        if (feed ? v.lackedBy(*feed) : v.lackedBy(n)) return;  // the other targets switch alone
        if (feed) {
            if (auto* undo =
                    noteUndo(slot, n, static_cast<int>(feed - n.rack->notes.data()), recordKey, x))
                undo->relocated = relocated;
            applyFeedLaunch(*feed, v.kind, v.clip, v.anchorSample, v.anchorBeat);
            feed->launch.tempo = v.tempo;
            if (relocated) {
                retimeLaunch(n, x.p);
                feed->launch.unanchored = true;
                feed->launchFresh = false;
            }
            return;
        }
        LaunchUndo* undo = noteUndo(slot, n, -1, recordKey, x);
        if (undo) undo->relocated = relocated;
        applyLaunch(n, v.on(n), undo);
        n.launch.now.tempo = v.tempo;
        if (relocated) {
            retimeLaunch(n, x.p);
            launchRelocated(n);
        }
        LaunchAck ack;
        ack.track = v.track.n;
        ack.clip = v.clip.n;
        ack.scene = v.scene;
        ack.epoch = v.epoch;
        ack.action = static_cast<std::uint8_t>(v.action);
        ack.stream = v.target;
        ack.anchorSample = v.anchorSample;
        ack.anchorBeat = v.anchorBeat;
        ack.tempo = v.tempo;
        ack.songFrame = v.songFrame;
        ack.key = key;
        ack.slot = indexOf(slot);
        ack.slotGeneration = LaunchSlot::generation(slot.state.load(std::memory_order_acquire));
        pushAck(x.side, ack);
        notifyMain();
    });
}

void LaunchQueue::settleKey(LaunchSlot& slot, std::int64_t atSwitch) SUPPLE_RT {
    // The first switch sets the key, over the one an early half set from an
    // earlier shift: that half's record does not match this switch, nor does
    // the other executor's under another shift, so neither is heard exactly.
    if (!slot.keyAtSwitch.exchange(true, std::memory_order_acq_rel)) {
        const std::int64_t early = slot.key.exchange(atSwitch, std::memory_order_acq_rel);
        if (early == INT64_MIN || early == atSwitch) return;
    } else if (slot.key.load(std::memory_order_acquire) == atSwitch) {
        return;
    }
    unsettle();
}

LaunchUndo* LaunchQueue::noteUndo(const LaunchSlot& slot, Node& n, int feed, std::int64_t key,
                                  const Pass& x) SUPPLE_RT {
    LaunchUndo* undo = noteLaunchUndo(n, feed, key, x.epoch, indexOf(slot));
    if (undo) undo->generation = LaunchSlot::generation(slot.state.load(std::memory_order_acquire));
    return undo;
}

void LaunchQueue::pushAck(Side side, const LaunchAck& ack) SUPPLE_RT {
    const bool lose =
        side == Side::Renderer && testHooks.dropRendererAcks.load(std::memory_order_relaxed);
    if (!lose && acks_[side]->push(ack)) return;
    faults.acksDropped.fetch_add(1, std::memory_order_relaxed);
    // Judged by the main thread once it knows whether the switch was heard.
    if (!ackDrops_[side]->push({ack.epoch, ack.key}))
        faults.dropsUnknown.fetch_add(1, std::memory_order_relaxed);
}

void LaunchQueue::done(LaunchSlot& slot, ExecutorMask mine) SUPPLE_RT {
    const ExecutorMask required = slot.required.load(std::memory_order_relaxed);
    const ExecutorMask was = slot.done.fetchOr(mine, std::memory_order_acq_rel);
    if (!was.contains(required) && (was | mine).contains(required)) {
        queued_.fetch_sub(1, std::memory_order_acq_rel);
        notifyMain();
    }
}

void LaunchQueue::unsettle() SUPPLE_RT {
    faults.unsettled.fetch_add(1, std::memory_order_relaxed);
    notifyMain();
}

void LaunchQueue::passedPending() SUPPLE_RT {
    faults.passedPending.fetch_add(1, std::memory_order_relaxed);
    unsettle();
}

void LaunchQueue::playStartMissed(LaunchFaults::PlayStartMiss path) SUPPLE_RT {
    faults.playStartMissed[std::size_t(path)].fetch_add(1, std::memory_order_relaxed);
    unsettle();
}

// --- Leaving an epoch -----------------------------------------------------------

void LaunchQueue::leave(ExecutorMask mine, NodeClass cls, Plan* p, std::uint64_t left,
                        std::uint64_t entered, std::int64_t end, bool judge) SUPPLE_RT {
    // The verdicts before the end is published: a renderer settling by it reads
    // them.
    leaveSlots(mine, p, left, end, judge, entered);
    if (judge) noteHeardEnd(left, entered, end);
    if (p) takeBackNodes(*p, cls, left, end);
    markLeft(mine, left, entered);
}

void LaunchQueue::leavePending(std::uint64_t left, bool undos) SUPPLE_RT {
    pendingLeave_ = left;
    pendingUndos_ = undos;
    testHooks.leavePending.store(true, std::memory_order_release);
}

void LaunchQueue::leaveAgain(std::uint64_t left, std::uint64_t entered) SUPPLE_RT {
    markLeft(kRendererBit, left, entered);
    pendingUndos_ = true;  // whatever the earlier leave left behind
}

bool LaunchQueue::settleLeave(Plan& p, std::uint64_t epoch, std::int64_t stream) SUPPLE_RT {
    if (testHooks.rendererLeavesLate.load(std::memory_order_relaxed)) return false;
    const std::uint64_t left = pendingLeave_;
    if (entered() <= left) return false;  // not yet
    auto end = heardEnd(left);
    if (!end) {
        end = INT64_MIN;  // reused before it was read: unheard, counted
        faults.unsettled.fetch_add(1, std::memory_order_relaxed);
    }
    pendingLeave_ = UINT64_MAX;
    pendingUndos_ = false;
    leaveSlots(kRendererBit, &p, left, *end);
    takeBackNodes(p, NodeClass::Rendered, left, *end);
    markLeft(kRendererBit, left, left + 1);
    // The late span's end, where it is in this epoch. A span of an earlier epoch
    // ended with that epoch, all of it rendered before this settle.
    if (lateEpoch_.load(std::memory_order_relaxed) == epoch)
        lateEnd_.store(stream, std::memory_order_release);
    testHooks.leavePending.store(false, std::memory_order_release);
    return true;
}

void LaunchQueue::renderPending(std::uint64_t epoch) SUPPLE_RT {
    // Rendering with switches the listener may not have heard still in place:
    // these frames are not as heard.
    if (!pendingUndos_ || lateEpoch_.load(std::memory_order_relaxed) == epoch) return;
    lateEnd_.store(INT64_MAX, std::memory_order_release);
    lateEpoch_.store(epoch, std::memory_order_release);
    unsettle();
}

bool LaunchQueue::unswitchedBefore(Plan& p, std::uint64_t epoch, std::int64_t end) const SUPPLE_RT {
    if (queued_.load() == 0) return false;
    for (const LaunchSlot& slot : *slots_) {
        const std::uint64_t st = slot.state.load();
        const std::uint64_t was = LaunchSlot::status(st);
        if ((was != LaunchSlot::kPending && was != LaunchSlot::kCommitted &&
             was != LaunchSlot::kApplied) ||
            slot.epoch.load(std::memory_order_relaxed) != epoch ||
            slot.done.load(std::memory_order_acquire).contains(kRendererBit))
            continue;
        const SlotView v(slot, st);
        bool found = false;
        forEachTarget(p, NodeClass::Rendered, v.track, [&](Node& n, NotesFeed* feed) {
            if (v.frames(n, feed, v.target).first() < end) found = true;
        });
        if (found) return true;
    }
    return false;
}

bool LaunchQueue::heldByLeave(Plan& p, std::uint64_t epoch, std::int64_t stream,
                              std::int64_t end) SUPPLE_RT {
    return pending() && !settleLeave(p, epoch, stream) && unswitchedBefore(p, epoch, end);
}

bool LaunchQueue::heldForAgain(Plan& p, std::uint64_t epoch, std::int64_t end,
                               bool giveUp) SUPPLE_RT {
    bool gaveUp = false;
    for (LaunchSlot& slot : *slots_) {
        const std::uint64_t st = slot.state.load();
        const std::uint64_t was = LaunchSlot::status(st);
        // Free or pending too while the main thread places it again: held for
        // until it is pending in this epoch. A free slot's epoch says nothing:
        // publishing writes the new epoch before the slot turns pending, and a
        // renderer that took that for placed would render past the frame.
        // Committed: not switched where another track of its launch was.
        if (was == LaunchSlot::kMissed) continue;
        if (slot.againEpoch.load(std::memory_order_acquire) != epoch) continue;
        if (was != LaunchSlot::kFree && slot.epoch.load(std::memory_order_relaxed) >= epoch)
            continue;  // placed again already
        if (was == LaunchSlot::kApplied &&
            slot.verdict.load(std::memory_order_acquire) == LaunchSlot::kHeard)
            continue;  // not placed again
        const SlotView v(slot, st);
        const std::int64_t target = slot.againAt.load(std::memory_order_relaxed);
        bool reaches = false;
        // Its first frame on this executor's targets there, and the frame that
        // placing it checks the horizon against (the target, no shift).
        forEachTarget(p, NodeClass::Rendered, v.track, [&](Node& n, NotesFeed* feed) {
            const std::int64_t placed = earlyFrame(target, launchEarly(n, v.kind, v.playerIn(n)));
            if (std::min(v.frames(n, feed, target).first(), placed) < end) reaches = true;
        });
        if (!reaches) continue;
        if (!giveUp) return true;
        std::uint64_t expect = epoch;
        if (slot.againEpoch.compare_exchange_strong(expect, UINT64_MAX)) {
            faults.againOutlasted.fetch_add(1, std::memory_order_relaxed);
            faults.unsettled.fetch_add(1, std::memory_order_relaxed);
            gaveUp = true;
        }
    }
    if (gaveUp) notifyMain();
    return false;
}

void LaunchQueue::noteHeardEnd(std::uint64_t left, std::uint64_t entered,
                               std::int64_t end) SUPPLE_RT {
    // The epoch left, and each one skipped since (never played: nothing heard).
    for (std::uint64_t e = left; e < entered && e - left < kHeardEnds; ++e) {
        HeardEnd& h = heardEnds_[e % kHeardEnds];
        h.epoch.store(UINT64_MAX, std::memory_order_release);  // being written
        h.end.store(e == left ? end : 0, std::memory_order_release);
        h.epoch.store(e, std::memory_order_release);
    }
    entered_.store(entered, std::memory_order_release);
}

std::optional<std::int64_t> LaunchQueue::heardEnd(std::uint64_t epoch) const SUPPLE_RT {
    const HeardEnd& h = heardEnds_[epoch % kHeardEnds];
    if (h.epoch.load(std::memory_order_acquire) != epoch) return std::nullopt;
    const std::int64_t end = h.end.load(std::memory_order_acquire);
    if (h.epoch.load(std::memory_order_acquire) != epoch) return std::nullopt;  // rewritten
    return end;
}

bool LaunchQueue::slotHeard(const LaunchSlot& s, const Plan* plan,
                            std::int64_t end) const SUPPLE_RT {
    const std::uint8_t verdict = s.verdict.load(std::memory_order_acquire);
    if (verdict != LaunchSlot::kNoVerdict) return verdict == LaunchSlot::kHeard;
    return slotKey(s, plan) < end;
}

void LaunchQueue::leaveSlots(ExecutorMask mine, const Plan* plan, std::uint64_t left,
                             std::int64_t end, bool judge, std::uint64_t entered) SUPPLE_RT {
    for (LaunchSlot& s : *slots_) {
        if (LaunchSlot::status(s.state.load(std::memory_order_acquire)) != LaunchSlot::kApplied)
            continue;
        const std::uint64_t e = s.epoch.load(std::memory_order_relaxed);
        if (judge && e >= left && (e == left || e < entered)) {
            std::uint8_t none = LaunchSlot::kNoVerdict;
            const std::uint8_t v =
                e == left && slotKey(s, plan) < end ? LaunchSlot::kHeard : LaunchSlot::kUnheard;
            (void)s.verdict.compare_exchange_strong(none, v, std::memory_order_acq_rel);
        }
        if (e == left && !slotHeard(s, plan, end)) done(s, mine);
    }
}

void LaunchQueue::takeBackNodes(Plan& p, NodeClass cls, std::uint64_t epoch,
                                std::int64_t end) SUPPLE_RT {
    for (Node& n : p.nodes)
        if (inClass(cls, n.live)) takeBackNode(p, n, epoch, end);
}

void LaunchQueue::takeBackJoined(Plan& p, std::uint64_t entered) SUPPLE_RT {
    for (Node& n : p.nodes) {
        if (!n.live || !n.launchUndos || n.launchUndos->count == 0) continue;
        // (The renderer applies nothing in an epoch while its leave of the one before is pending,
        // so all are of one.)
        const std::uint64_t left = n.launchUndos->records[0].epoch;
        if (left < entered) takeBackNode(p, n, left, heardEnd(left).value_or(INT64_MIN));
    }
}

void LaunchQueue::takeBackNode(Plan& p, Node& n, std::uint64_t epoch, std::int64_t end) SUPPLE_RT {
    if (!n.launchUndos || n.launchUndos->count == 0) return;
    // Each record is judged once, here: by its slot's verdict, or, applied
    // as a relocation in this epoch, by its frame against the end. A slot
    // reused since was spent heard (it is free again only once its switch is
    // known heard), so its record stays, whatever the end says.
    for (std::size_t i = 0; i < n.launchUndos->count; ++i) {
        LaunchUndo& u = n.launchUndos->records[i];
        if (u.epoch != epoch) continue;
        const LaunchSlot* slot =
            u.slot >= 0 && std::size_t(u.slot) < kSlots ? &(*slots_)[std::size_t(u.slot)] : nullptr;
        if (u.relocated || !slot)
            u.undo = u.key >= end;
        else if (LaunchSlot::generation(slot->state.load(std::memory_order_acquire)) !=
                 u.generation)
            u.undo = false;
        else
            u.undo = !slotHeard(*slot, &p, end);
    }
    bool inexact = false;
    if (takeBackLaunches(n, epoch, end, &inexact) && inexact) {
        faults.undoLost.fetch_add(1, std::memory_order_relaxed);
        notifyMain();
    }
}

void LaunchQueue::markLeft(ExecutorMask mine, std::uint64_t left, std::uint64_t entered) SUPPLE_RT {
    bool marked = false;
    for (LaunchSlot& s : *slots_) {
        if (LaunchSlot::status(s.state.load(std::memory_order_acquire)) != LaunchSlot::kApplied)
            continue;
        const std::uint64_t e = s.epoch.load(std::memory_order_relaxed);
        if (e >= left && e < std::max(entered, left + 1)) {
            s.left.fetchOr(mine, std::memory_order_acq_rel);
            marked = true;
        }
    }
    if (marked) notifyMain();
}

// --- Returns to the arrangement -------------------------------------------------

void LaunchQueue::ackReturn(Side side, const Node& n, std::uint64_t epoch, std::int64_t stream,
                            std::uint64_t generation) SUPPLE_RT {
    LaunchAck ack;
    ack.track = n.id.n;
    ack.epoch = epoch;
    ack.action = static_cast<std::uint8_t>(LaunchLogEntry::Action::Arrangement);
    // On the node's timeline, as a launch's target is: a latency-delayed node
    // switches its input timelineShift frames behind the stream.
    ack.stream = stream - n.timelineShift;
    ack.key = stream;
    ack.returned = true;
    ack.generation = generation;
    if (!acks_[side]->push(ack)) faults.returnsDropped.fetch_add(1, std::memory_order_relaxed);
}

void LaunchQueue::ackReturns(const Plan* previous, const Plan& next, NodeClass cls, Side side,
                             std::uint64_t epoch, std::int64_t stream) SUPPLE_RT {
    if (!previous) return;
    bool any = false;
    const auto ack = [&](const Node& n) SUPPLE_RT {
        ackReturn(side, n, epoch, stream, next.generation);
        any = true;
    };
    // (The renderer hands on nodes that were the callback's, but it has not run them.)
    const NodeClass ran = side == Side::Renderer ? NodeClass::Rendered : cls;
    for (const Node& n : previous->nodes)
        if (inClass(ran, n.live) && n.launch.now.kind != LaunchState::Kind::Arrangement &&
            !findNode(next, n.id))
            ack(n);
    // Node::reads says what the executor goes on with. What the listener has heard of a launch by
    // then is another question: it is this queue's, which answers it by where the device is.
    for (const Node& n : next.nodes)
        if (n.reads.returned && inClass(cls, n.live)) ack(n);
    if (any) notifyMain();
}

void LaunchQueue::ackClassMoves(const Plan& old, const Plan* skipped, const Plan& next,
                                bool carried, std::uint64_t epoch, std::int64_t stream) SUPPLE_RT {
    // The renderer left its rendered nodes in `old` (and those of a skipped
    // plan) when it adopted a newer plan, before this handoff was published.
    bool any = false;
    for (const Node& n : next.nodes) {
        const Node* const o = findNode(old, n.id);
        if (!o) continue;
        const Node* before = o;  // the state that restarts
        if (o->live) {
            if (n.live) continue;  // adoption carries the callback's own on
        } else {
            if (skipped) {
                before = findNode(*skipped, n.id);
                if (!before || before->skipLive) continue;  // ackSkipped judged it
            }
            // Rendered throughout, or carried by the renderer.
            if (!n.live || carried) continue;
        }
        if (before->launch.now.kind == LaunchState::Kind::Arrangement) continue;
        ackReturn(Side::Callback, n, epoch, stream, next.generation);
        any = true;
    }
    if (any) notifyMain();
}

void LaunchQueue::ackSkipped(const Plan* live, const Plan* base, Plan& skipped) SUPPLE_RT {
    // Only skipLive is written here: the renderer may still read the rest of the
    // plan.
    bool any = false;
    for (Node& n : skipped.nodes) {
        const Node* const o = live ? findNode(*live, n.id) : nullptr;
        const Node* const before = base ? findNode(*base, n.id) : o;
        const bool judged = base && before && before->skipLive;
        n.skipLive = n.live || judged;
        if (!o || o->live || !n.live || judged || !before) continue;
        if (before->launch.now.kind == LaunchState::Kind::Arrangement) continue;
        ackReturn(Side::Callback, n, skipped.hand.epoch, skipped.hand.at, skipped.generation);
        any = true;
    }
    if (any) notifyMain();
}

}  // namespace supple::engine::detail
