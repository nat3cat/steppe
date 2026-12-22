// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launch_queue.h"

#include <algorithm>
#include <cstddef>

#include "clip_launch.h"
#include "plan.h"
#include "rack_runtime.h"

namespace supple::engine::detail {

namespace {

// A launch's targets in `p` that an executor class runs: its track's channel, when it has clips,
// and each rack Notes feed that follows the track (ADR-0097, dated revision 2026-11-20).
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

}  // namespace

std::int64_t launchShift(const Plan* plan, model::Id track) {
    if (!plan) return 0;
    for (const Node& n : plan->nodes)
        if (n.id == track && !n.players.empty()) return n.timelineShift;
    return 0;
}

std::int64_t slotKey(const LaunchSlot& s, const Plan* plan) SUPPLE_RT {
    if (const std::int64_t key = s.key.load(std::memory_order_acquire); key != INT64_MIN)
        return key;
    const model::Id track{model::Kind::Track,
                          static_cast<std::uint32_t>(s.track.load(std::memory_order_relaxed))};
    return s.target.load(std::memory_order_relaxed) + launchShift(plan, track);
}

std::uint32_t LaunchQueue::switchesAt(Plan& p, NodeClass cls, std::uint64_t epoch,
                                      std::int64_t stream, std::uint32_t k, Side side) SUPPLE_RT {
    const bool renderer = side == Side::Renderer;
    const ExecutorMask mine = cls == NodeClass::All ? kBothBits
                              : renderer            ? kRendererBit
                                                    : kLiveBit;
    // The horizon before the queue (sequentially consistent): the main
    // thread publishes a slot, then reads this; so either it sees how far
    // this block may go, or this executor sees the slot (LaunchSlot).
    horizon_[side].epoch.store(epoch);
    horizon_[side].end.store(stream + k);
    // The renderer's leave of an epoch the callback had not left (its wait
    // timed out) waits for the callback's end: until then nothing applies
    // and nothing is taken back (round 201 F2), and such a block does not
    // count as run (what it passed it did not switch: round 207). Since
    // round 209 the renderer holds before the first frame of any launch of
    // its epoch it has targets of and has not switched (heldByLeave),
    // and the callback, playing only what was rendered, cannot apply one
    // before it; a passed launch is counted (launchPassedPending_) and marks
    // the capture (round 214).
    if (renderer && pendingLeave_ != UINT64_MAX && !settleLeave(p, epoch, stream)) {
        // Rendering with switches the listener may not have heard still in
        // place: these frames are not as heard (round 209: marked here, as
        // they are rendered, not at the relocation).
        if (pendingUndos_ && lateEpoch_.load(std::memory_order_relaxed) != epoch) {
            lateEnd_.store(INT64_MAX, std::memory_order_release);
            lateEpoch_.store(epoch, std::memory_order_release);
            faults.unsettled.fetch_add(1, std::memory_order_relaxed);
            notifyMain();
        }
        // Passing a launch of this epoch it has not switched, on a target of
        // its own: these frames lack it (switched once settled, late), so a
        // capture over them is not as heard (round 207). Unreachable since
        // the hold (round 209): counted should a path reach it (round 214).
        if (queued_.load() != 0 && passedEpoch_ != epoch)
            for (const LaunchSlot& slot : *slots_) {
                const std::uint64_t was = LaunchSlot::status(slot.state.load());
                if ((was != LaunchSlot::kCommitted && was != LaunchSlot::kApplied) ||
                    slot.epoch.load(std::memory_order_relaxed) != epoch ||
                    slot.done.load(std::memory_order_acquire).contains(mine))
                    continue;
                const model::Id track{
                    model::Kind::Track,
                    static_cast<std::uint32_t>(slot.track.load(std::memory_order_relaxed))};
                const std::int64_t target = slot.target.load(std::memory_order_relaxed);
                bool passing = false;
                forEachTarget(p, cls, track, [&](Node& n, NotesFeed*) {
                    if (target + n.timelineShift < stream + k) passing = true;
                });
                if (!passing) continue;
                passedEpoch_ = epoch;
                lateEnd_.store(INT64_MAX, std::memory_order_release);
                lateEpoch_.store(epoch, std::memory_order_release);
                passedPending(LaunchFaults::PassedPending::RenderedPast);
                break;
            }
        return k;
    }
    const bool lastValid = side_[side].lastValid;
    const std::uint64_t lastEpoch = side_[side].lastEpoch;
    const std::int64_t lastStream = side_[side].lastStream;
    // A call again at the same stream (a block that did not advance) has
    // switched what was due there already.
    const bool repeat = lastValid && lastEpoch == epoch && lastStream == stream;
    side_[side].lastValid = true;
    side_[side].lastEpoch = epoch;
    side_[side].lastStream = stream;
    // A new epoch for this executor: what it applied in the one it left and
    // the listener did not hear goes back (ADR-0097, dated 2026-11-26).
    // (Each executor takes back at its leave of an epoch: round 203 F1.)
    if (queued_.load() == 0) return k;
    std::int64_t soonest = INT64_MAX;
    for (LaunchSlot& slot : *slots_) {
        std::uint64_t st = slot.state.load();
        const std::uint64_t was = LaunchSlot::status(st);
        if (was != LaunchSlot::kPending && was != LaunchSlot::kCommitted &&
            was != LaunchSlot::kApplied)
            continue;
        if (was == LaunchSlot::kApplied && slot.done.load(std::memory_order_acquire).contains(mine))
            continue;
        const std::uint64_t slotEpoch = slot.epoch.load(std::memory_order_relaxed);
        const model::Id track{model::Kind::Track, static_cast<std::uint32_t>(
                                                      slot.track.load(std::memory_order_relaxed))};
        const model::Id clip{model::Kind::Clip,
                             static_cast<std::uint32_t>(slot.clip.load(std::memory_order_relaxed))};
        const std::uint64_t scene = slot.scene.load(std::memory_order_relaxed);
        const auto action =
            static_cast<LaunchLogEntry::Action>(slot.action.load(std::memory_order_relaxed));
        const LaunchState::Kind kind = launchKind(action);
        const std::int64_t target = slot.target.load(std::memory_order_relaxed);
        const std::int64_t anchorSample = slot.anchorSample.load(std::memory_order_relaxed);
        const double anchorBeat = slot.anchorBeat.load(std::memory_order_relaxed);
        const std::int64_t songFrame = slot.songFrame.load(std::memory_order_relaxed);
        // Its switch frame, as heard (the track's channel's shift): what each
        // target records to take back an unheard switch (LaunchUndo::key),
        // set in the slot by the first executor to apply it and read by all
        // (round 201 F2).
        std::int64_t key = slotKey(slot, &p);
        const int slotIndex = static_cast<int>(&slot - &(*slots_)[0]);
        // Switches this class's targets that `when` accepts. `relocated`: at
        // its first block after leaving the slot's epoch, as a relocation.
        const auto apply = [&](auto when, bool relocated) SUPPLE_RT {
            // The key as of the switch (round 203 F3): set again from the
            // shift this executor switches with; another found by the other
            // executor's switch marks the capture.
            if (!relocated && when(target + launchShift(&p, track))) {
                const std::int64_t atSwitch = target + launchShift(&p, track);
                if (!slot.keyAtSwitch.exchange(true, std::memory_order_acq_rel)) {
                    // An early half under another shift took it at a frame
                    // this switch does not match: not called heard exactly.
                    if (const std::int64_t early =
                            slot.key.exchange(atSwitch, std::memory_order_acq_rel);
                        early != INT64_MIN && early != atSwitch) {
                        faults.unsettled.fetch_add(1, std::memory_order_relaxed);
                        notifyMain();
                    }
                } else if (slot.key.load(std::memory_order_acquire) != atSwitch) {
                    faults.unsettled.fetch_add(1, std::memory_order_relaxed);
                    notifyMain();
                }
                key = slot.key.load(std::memory_order_acquire);
            }
            // A relocation's record is judged by where it applied in this
            // epoch (its first frame here).
            const std::int64_t recordKey = relocated ? stream : key;
            const auto note = [&](Node& n, int feedIndex) SUPPLE_RT {
                LaunchUndo* u = noteLaunchUndo(n, feedIndex, recordKey, epoch, slotIndex);
                if (u) {
                    u->relocated = relocated;
                    u->generation = slot.state.load(std::memory_order_acquire) >> 3;
                }
                return u;
            };
            forEachTarget(p, cls, track, [&](Node& n, NotesFeed* feed) {
                if (!when(target + n.timelineShift)) return;
                if (feed) {
                    (void)note(n, static_cast<int>(feed - n.rack->notes.data()));
                    applyFeedLaunch(*feed, kind, clip, anchorSample, anchorBeat);
                    if (relocated) {
                        feed->launch.unanchored = true;
                        feed->launchFresh = false;
                    }
                    return;
                }
                LaunchAction a;
                a.kind = kind;
                a.player = kind == LaunchState::Kind::Clip ? playerOf(n, clip) : -1;
                // A plan without the clip (only while an edit that removed it
                // reaches this executor): the other targets switch alone.
                if (kind == LaunchState::Kind::Clip && a.player < 0) return;
                a.anchorSample = anchorSample;
                a.anchorBeat = anchorBeat;
                LaunchUndo* undo = note(n, -1);
                if (undo) undo->rotated = true;
                applyLaunch(n, a, undo ? &undo->warmSwapped : nullptr);
                if (relocated) launchRelocated(n);
                LaunchAck ack;
                ack.track = track.n;
                ack.clip = clip.n;
                ack.scene = scene;
                ack.epoch = slotEpoch;
                ack.action = static_cast<std::uint8_t>(action);
                ack.stream = target;
                ack.anchorSample = anchorSample;
                ack.anchorBeat = anchorBeat;
                ack.songFrame = songFrame;
                ack.key = key;
                ack.slot = slotIndex;
                ack.slotGeneration = slot.state.load(std::memory_order_acquire) >> 3;
                if ((renderer && testHooks.dropRendererAcks.load(std::memory_order_relaxed)) ||
                    !acks_[side]->push(ack)) {
                    faults.acksDropped.fetch_add(1, std::memory_order_relaxed);
                    // Judged by the main thread once it knows whether the
                    // switch was heard (judgeAckDrops).
                    if (!ackDrops_[side]->push({slotEpoch, key}))
                        faults.dropsUnknown.fetch_add(1, std::memory_order_relaxed);
                }
                notifyMain();
            });
        };
        if (slotEpoch != epoch) {
            // Applied in an epoch this executor has left, or never ran: what
            // it had not switched there switches now.
            if (was == LaunchSlot::kApplied && slotEpoch < epoch) {
                // Unless its switch was not heard: then this executor took
                // back what it had applied (takeBackNodes), and the main
                // thread places it again (ADR-0097, dated 2026-11-26).
                // By its verdict (round 203 F1), which the callback wrote
                // as it left that epoch; the renderer, ahead of it, waits.
                const std::uint8_t verdict = slot.verdict.load(std::memory_order_acquire);
                if (verdict == 0 && renderer) continue;
                if (verdict != 1) {
                    done(slot, mine);
                    continue;
                }
                const bool ran = lastValid && lastEpoch == slotEpoch;
                apply([&](std::int64_t at) { return !ran || at > lastStream; }, true);
                done(slot, mine);
            }
            continue;  // pending or committed: the main thread places it again
        }
        bool any = false, passed = false, due = false, lacking = false, allPassed = true;
        std::int64_t first = INT64_MAX, after = INT64_MAX;
        forEachTarget(p, cls, track, [&](Node& n, NotesFeed* feed) {
            const std::int64_t at = target + n.timelineShift;
            if (at >= stream) allPassed = false;
            // A channel with clip chains takes it its lead early as well
            // (prelaunch), and a pitch-keeping one its warm-up early
            // (prewarm, S3 step D): the first of them decides it.
            const int player = kind == LaunchState::Kind::Clip ? playerOf(n, clip) : -1;
            const std::int64_t early = earlyFrame(at, feed ? 0 : launchEarly(n, kind, player));
            const std::int64_t chain = earlyFrame(at, feed ? 0 : n.launchLead);
            // A modulated clip chain's entry (ADR-0096 M5, G1).
            const std::int64_t entry = !feed && n.modClipChain && kind == LaunchState::Kind::Clip
                                           ? earlyFrame(at, launchEntryLead(n))
                                           : at;
            any = true;
            first = std::min(first, early);
            if (early < stream) passed = true;  // (consulted only while undecided)
            if (early == stream || chain == stream || entry == stream || at == stream) {
                due = true;
                lacking =
                    lacking || (!feed && kind == LaunchState::Kind::Clip && playerOf(n, clip) < 0);
            }
            for (const std::int64_t f : {early, chain, entry, at})
                if (f > stream) after = std::min(after, f);
        });
        if (!any) {  // nothing of it runs here
            if (was == LaunchSlot::kApplied) done(slot, mine);
            continue;
        }
        // Applied by the other executor while this one passed its frames
        // without looking (the renderer, its leave of the epoch before held
        // late until the callback's end is known): switched now, at this
        // block, as a relocation switches (playing by its phase from here,
        // as the other executor's targets do), so no target of it is left
        // behind (round 207). Unreachable since the hold (round 209):
        // counted, and the capture marked (round 214).
        if (was == LaunchSlot::kApplied && allPassed && !due) {
            apply([&](std::int64_t at) { return at < stream; }, true);
            done(slot, mine);
            passedPending(LaunchFaults::PassedPending::SwitchedLate);
            continue;
        }
        if (was == LaunchSlot::kPending) {
            // Undecided at (or past) a frame of its: never taken there.
            if ((passed || due) &&
                slot.state.compare_exchange_strong(st, LaunchSlot::with(st, LaunchSlot::kMissed))) {
                queued_.fetch_sub(1, std::memory_order_acq_rel);
                if (slot.playStart.load(std::memory_order_relaxed))
                    playStartMissed(LaunchFaults::PlayStartMiss::PassedPending);
                notifyMain();
            }
            if (!passed && !due) soonest = std::min(soonest, first);
            continue;
        }
        if (was == LaunchSlot::kCommitted) {
            if (!passed && !due) {
                soonest = std::min(soonest, first);
                continue;
            }
            // Past a frame (the horizons rule it out) or the track's plan
            // lacks the clip: voided before anything switched, placed again.
            if (passed || lacking) {
                if (slot.state.compare_exchange_strong(st,
                                                       LaunchSlot::with(st, LaunchSlot::kVoided))) {
                    queued_.fetch_sub(1, std::memory_order_acq_rel);
                    if (passed && slot.playStart.load(std::memory_order_relaxed))
                        playStartMissed(LaunchFaults::PlayStartMiss::PassedCommitted);
                    notifyMain();
                }
                continue;
            }
            // The first target to switch decides for all of them.
            if (!slot.state.compare_exchange_strong(st,
                                                    LaunchSlot::with(st, LaunchSlot::kApplied)) &&
                LaunchSlot::status(st) != LaunchSlot::kApplied)
                continue;  // voided, or rewritten
        }
        if (due && !repeat) {
            // The first executor to apply it sets the key all record.
            std::int64_t unset = INT64_MIN;
            if (!slot.key.compare_exchange_strong(unset, key, std::memory_order_acq_rel))
                key = unset;
            forEachTarget(p, cls, track, [&](Node& n, NotesFeed* feed) {
                if (feed) return;
                const std::int64_t at = target + n.timelineShift;
                LaunchAction a;
                a.kind = kind;
                a.player = kind == LaunchState::Kind::Clip ? playerOf(n, clip) : -1;
                if (kind == LaunchState::Kind::Clip && a.player < 0) return;
                const bool chain = n.launchLead > 0 && earlyFrame(at, n.launchLead) == stream;
                const bool warm = launchWarms(n, kind, a.player) &&
                                  earlyFrame(at, launchWarmLead(n, kind, a.player)) == stream;
                // The incoming clip chain's entry, one grid interval before
                // its input switches (ADR-0096 M5, G1).
                const bool enter = n.modClipChain && kind == LaunchState::Kind::Clip &&
                                   earlyFrame(at, launchEntryLead(n)) == stream;
                if (!chain && !warm && !enter) return;
                a.anchorSample = anchorSample;
                a.anchorBeat = anchorBeat;
                // Taken back unheard: only what this early half sets (the
                // entry, the input switch, the warm-up).
                if (LaunchUndo* undo = noteLaunchUndo(n, -1, key, epoch, slotIndex)) {
                    undo->early = true;
                    undo->generation = slot.state.load(std::memory_order_acquire) >> 3;
                }
                if (enter) preenter(n, a, key);
                if (chain) prelaunch(n, a, key);
                if (warm) prewarm(n, a, target, key);
            });
            apply([&](std::int64_t at) { return at == stream; }, false);
        }
        if (after != INT64_MAX)
            soonest = std::min(soonest, after);
        else
            done(slot, mine);
    }
    if (soonest != INT64_MAX)
        k = static_cast<std::uint32_t>(std::min<std::int64_t>(k, soonest - stream));
    return k;
}

void LaunchQueue::noteHeardEnd(std::uint64_t left, std::uint64_t entered,
                               std::int64_t end) SUPPLE_RT {
    // The epoch left, and each one skipped since (never played: nothing heard).
    for (std::uint64_t e = left; e < entered && e - left < heardEnds_.size(); ++e) {
        HeardEnd& h = heardEnds_[e % heardEnds_.size()];
        h.epoch.store(UINT64_MAX, std::memory_order_release);  // being written
        h.end.store(e == left ? end : 0, std::memory_order_release);
        h.epoch.store(e, std::memory_order_release);
    }
    entered_.store(entered, std::memory_order_release);
}

std::optional<std::int64_t> LaunchQueue::heardEnd(std::uint64_t epoch) const SUPPLE_RT {
    const HeardEnd& h = heardEnds_[epoch % heardEnds_.size()];
    if (h.epoch.load(std::memory_order_acquire) != epoch) return std::nullopt;
    const std::int64_t end = h.end.load(std::memory_order_acquire);
    if (h.epoch.load(std::memory_order_acquire) != epoch) return std::nullopt;  // rewritten
    return end;
}

bool LaunchQueue::slotHeard(const LaunchSlot& s, const Plan* plan,
                            std::int64_t end) const SUPPLE_RT {
    const std::uint8_t verdict = s.verdict.load(std::memory_order_acquire);
    if (verdict != 0) return verdict == 1;
    return slotKey(s, plan) < end;
}

void LaunchQueue::done(LaunchSlot& slot, ExecutorMask mine) SUPPLE_RT {
    const ExecutorMask required = slot.required.load(std::memory_order_relaxed);
    const ExecutorMask was = slot.done.fetchOr(mine, std::memory_order_acq_rel);
    if (!was.contains(required) && (was | mine).contains(required)) {
        queued_.fetch_sub(1, std::memory_order_acq_rel);
        notifyMain();
    }
}

void LaunchQueue::leaveSlots(ExecutorMask mine, const Plan* plan, std::uint64_t left,
                             std::int64_t end, bool judge, std::uint64_t entered) SUPPLE_RT {
    for (LaunchSlot& s : *slots_) {
        if (LaunchSlot::status(s.state.load(std::memory_order_acquire)) != LaunchSlot::kApplied)
            continue;
        const std::uint64_t e = s.epoch.load(std::memory_order_relaxed);
        if (judge && e >= left && (e == left || e < entered)) {
            // The verdict, once (round 203 F1): by the end where the callback
            // played, unheard in an epoch it skipped.
            std::uint8_t none = 0;
            const std::uint8_t v = e == left && slotKey(s, plan) < end ? 1 : 2;
            (void)s.verdict.compare_exchange_strong(none, v, std::memory_order_acq_rel);
        }
        if (e != left) continue;
        if (!slotHeard(s, plan, end)) done(s, mine);
    }
}

void LaunchQueue::takeBackNodes(Plan& p, NodeClass cls, std::uint64_t epoch,
                                std::int64_t end) SUPPLE_RT {
    for (Node& n : p.nodes) {
        if (!inClass(cls, n.live)) continue;
        if (!n.launchUndos || n.launchUndos->count == 0) continue;
        // Each record judged once, here: by its slot's verdict, or, applied
        // as a relocation in this epoch, by its frame against the end.
        for (std::size_t i = 0; i < n.launchUndos->count; ++i) {
            LaunchUndo& u = n.launchUndos->records[i];
            if (u.epoch != epoch) continue;
            // A slot reused since was spent heard (a launch's lifetime rule:
            // its slot is free again only once its switch is known heard), so
            // its record stays, whatever the end says (round 209: an end
            // unknown after more epochs than the ring holds took back a
            // heard switch, and the node played what the log did not).
            const LaunchSlot* slot = u.slot >= 0 && std::size_t(u.slot) < slots_->size()
                                         ? &(*slots_)[std::size_t(u.slot)]
                                         : nullptr;
            if (u.relocated || !slot)
                u.undo = u.key >= end;
            else if ((slot->state.load(std::memory_order_acquire) >> 3) != u.generation)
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
    pendingUndos_ = true;  // marked as before, whatever it left behind
}

bool LaunchQueue::settleLeave(Plan& p, std::uint64_t epoch, std::int64_t stream) SUPPLE_RT {
    // The test hook holds the leave late: the callback's end not known yet.
    if (testHooks.rendererLeavesLate.load(std::memory_order_relaxed)) return false;
    const std::uint64_t left = pendingLeave_;
    if (entered_.load(std::memory_order_acquire) <= left) return false;  // not yet
    // The slots' verdicts are in; the end serves the relocations' records.
    auto end = heardEnd(left);
    if (!end) {
        end = INT64_MIN;  // reused before read: unheard, counted
        faults.unsettled.fetch_add(1, std::memory_order_relaxed);
    }
    pendingLeave_ = UINT64_MAX;
    pendingUndos_ = false;
    leaveSlots(kRendererBit, &p, left, *end);
    takeBackNodes(p, NodeClass::Rendered, left, *end);
    markLeft(kRendererBit, left, left + 1);
    // The late span's end, where it is in this epoch. A span of an earlier
    // epoch ended with that epoch, all of it rendered before the settle:
    // a leave settling here, at this epoch's first frame for one, is not its
    // end (round 225: it once took the span's end over, so a capture of
    // that epoch read afterwards lost launch_unsettled).
    if (lateEpoch_.load(std::memory_order_relaxed) == epoch)
        lateEnd_.store(stream, std::memory_order_release);
    // (No locate here: takeBackLaunches relocates each node it restores, and
    // a renderer settling before it rendered anything since its locate, as
    // at a play start it held for, has nothing else to clear; round 211 F2.)
    testHooks.leavePending.store(false, std::memory_order_release);
    return true;
}

void LaunchQueue::passedPending(LaunchFaults::PassedPending path) SUPPLE_RT {
    faults.passedPending[std::size_t(path)].fetch_add(1, std::memory_order_relaxed);
    faults.unsettled.fetch_add(1, std::memory_order_relaxed);  // the capture is not as heard
    notifyMain();
}

void LaunchQueue::playStartMissed(LaunchFaults::PlayStartMiss path) SUPPLE_RT {
    faults.playStartMissed[std::size_t(path)].fetch_add(1, std::memory_order_relaxed);
    faults.unsettled.fetch_add(1, std::memory_order_relaxed);  // the capture is not as heard
    notifyMain();
}

bool LaunchQueue::heldByLeave(Plan& p, std::uint64_t epoch, std::int64_t stream,
                              std::int64_t end) SUPPLE_RT {
    if (pendingLeave_ == UINT64_MAX || settleLeave(p, epoch, stream)) return false;
    if (queued_.load() == 0) return false;
    for (const LaunchSlot& slot : *slots_) {
        const std::uint64_t was = LaunchSlot::status(slot.state.load());
        if ((was != LaunchSlot::kPending && was != LaunchSlot::kCommitted &&
             was != LaunchSlot::kApplied) ||
            slot.epoch.load(std::memory_order_relaxed) != epoch ||
            slot.done.load(std::memory_order_acquire).contains(kRendererBit))
            continue;
        const model::Id track{model::Kind::Track, static_cast<std::uint32_t>(
                                                      slot.track.load(std::memory_order_relaxed))};
        const model::Id clip{model::Kind::Clip,
                             static_cast<std::uint32_t>(slot.clip.load(std::memory_order_relaxed))};
        const auto kind = launchKind(
            static_cast<LaunchLogEntry::Action>(slot.action.load(std::memory_order_relaxed)));
        const std::int64_t target = slot.target.load(std::memory_order_relaxed);
        bool held = false;
        // Its first frame on this executor's targets, its early halves
        // included (as switchesAt finds it).
        forEachTarget(p, NodeClass::Rendered, track, [&](Node& n, NotesFeed* feed) {
            const int player = kind == LaunchState::Kind::Clip ? playerOf(n, clip) : -1;
            const std::int64_t at = target + n.timelineShift;
            const std::int64_t first =
                std::min(earlyFrame(at, feed ? 0 : launchEarly(n, kind, player)),
                         earlyFrame(at, feed ? 0 : n.launchLead));
            if (first < end) held = true;
        });
        if (held) return true;
    }
    return false;
}

bool LaunchQueue::heldForAgain(Plan& p, std::uint64_t epoch, std::int64_t end,
                               bool giveUp) SUPPLE_RT {
    bool held = false;
    for (LaunchSlot& slot : *slots_) {
        const std::uint64_t st = slot.state.load();
        const auto was = LaunchSlot::status(st);
        // (Free or pending too while the main thread places it again: held
        // for until it is pending in this epoch. A free slot's epoch is not
        // read: publishLaunch writes the new epoch into the slot before it
        // turns pending, and a renderer that took that for placed rendered
        // past the frame, so the placement found the horizon passed and the
        // launch went to a later boundary.)
        if ((was != LaunchSlot::kApplied && was != LaunchSlot::kVoided &&
             was != LaunchSlot::kFree && was != LaunchSlot::kPending) ||
            slot.againEpoch.load(std::memory_order_acquire) != epoch ||
            (was != LaunchSlot::kFree &&
             slot.epoch.load(std::memory_order_relaxed) >= epoch) ||  // placed again already
            (was == LaunchSlot::kApplied &&
             slot.verdict.load(std::memory_order_acquire) == 1))  // heard: not placed again
            continue;
        const model::Id track{model::Kind::Track, static_cast<std::uint32_t>(
                                                      slot.track.load(std::memory_order_relaxed))};
        const model::Id clip{model::Kind::Clip,
                             static_cast<std::uint32_t>(slot.clip.load(std::memory_order_relaxed))};
        const auto kind = launchKind(
            static_cast<LaunchLogEntry::Action>(slot.action.load(std::memory_order_relaxed)));
        const std::int64_t target = slot.againAt.load(std::memory_order_relaxed);
        bool reaches = false;
        // Its first frame on this executor's targets there, early halves
        // included (as heldByLeave), and the frame placing it checks
        // the horizon against (launchHorizonsAllow: the target, no shift).
        forEachTarget(p, NodeClass::Rendered, track, [&](Node& n, NotesFeed* feed) {
            const int player = kind == LaunchState::Kind::Clip ? playerOf(n, clip) : -1;
            const std::int64_t early = feed ? 0 : launchEarly(n, kind, player);
            const std::int64_t at = target + n.timelineShift;
            const std::int64_t first =
                std::min({earlyFrame(at, early), earlyFrame(at, feed ? 0 : n.launchLead),
                          earlyFrame(target, launchEarly(n, kind, player))});
            if (first < end) reaches = true;
        });
        if (!reaches) continue;
        if (!giveUp) return true;
        std::uint64_t expect = epoch;
        if (slot.againEpoch.compare_exchange_strong(expect, UINT64_MAX)) {
            faults.againOutlasted.fetch_add(1, std::memory_order_relaxed);
            faults.unsettled.fetch_add(1,
                                       std::memory_order_relaxed);  // not as heard
            held = true;
        }
    }
    if (held) notifyMain();
    return false;
}

void LaunchQueue::ackReturns(Plan& next, NodeClass cls, Side side, std::uint64_t epoch,
                             std::int64_t stream) SUPPLE_RT {
    bool any = false;
    for (Node& n : next.nodes) {
        if (!n.launchReturned || !inClass(cls, n.live)) continue;
        n.launchReturned = false;
        LaunchAck ack;
        ack.track = n.id.n;
        ack.epoch = epoch;
        ack.action = static_cast<std::uint8_t>(LaunchLogEntry::Action::Arrangement);
        // On the node's timeline, as a launch's target is (a latency-delayed
        // node switches its input timelineShift frames behind the stream:
        // round 176 F2).
        ack.stream = stream - n.timelineShift;
        ack.key = ack.stream + n.timelineShift;  // as heard (LaunchSlot::key)
        ack.returned = true;
        ack.generation = next.generation;
        if (!acks_[side]->push(ack)) faults.returnsDropped.fetch_add(1, std::memory_order_relaxed);
        any = true;
    }
    if (any) notifyMain();
}

void LaunchQueue::ackClassMoves(const Plan& old, const Plan* skipped, const Plan& next,
                                bool carried, std::uint64_t epoch, std::int64_t stream) SUPPLE_RT {
    // `old` is the callback's previous plan: its live nodes are the
    // callback's own, and the renderer left its rendered ones (and those of
    // a skipped plan) when it adopted a newer plan, before this handoff was
    // published.
    bool any = false;
    for (const Node& n : next.nodes) {
        const Node* o = findNode(old, n.id);
        if (!o) continue;
        const Node* before = o;  // the state that restarts
        if (o->live) {
            if (n.live) continue;  // adopt() carries the callback's own on
        } else {
            if (skipped) {
                before = findNode(*skipped, n.id);
                if (!before || before->skipLive) continue;  // ackSkipped judged it
            }
            if (!n.live) continue;  // the renderer's, rendered throughout
            if (carried) continue;  // the renderer carried it (round 178 F1)
        }
        if (before->launch.now.kind == LaunchState::Kind::Arrangement) continue;
        LaunchAck ack;
        ack.track = n.id.n;
        ack.epoch = epoch;
        ack.action = static_cast<std::uint8_t>(LaunchLogEntry::Action::Arrangement);
        ack.stream = stream - n.timelineShift;
        ack.key = ack.stream + n.timelineShift;  // as heard (LaunchSlot::key)
        ack.returned = true;
        ack.generation = next.generation;
        if (!acks_[Side::Callback]->push(ack))
            faults.returnsDropped.fetch_add(1, std::memory_order_relaxed);
        any = true;
    }
    if (any) notifyMain();
}

void LaunchQueue::ackSkipped(const Plan* live, const Plan* base, Plan& skipped) SUPPLE_RT {
    // Only skipLive is written here: the renderer may still read the rest
    // of the plan.
    bool any = false;
    for (Node& n : skipped.nodes) {
        const Node* o = live ? findNode(*live, n.id) : nullptr;
        const Node* before = base ? findNode(*base, n.id) : o;
        const bool judged = base && before && before->skipLive;
        n.skipLive = n.live || judged;
        if (!o || o->live || !n.live || judged || !before) continue;
        if (before->launch.now.kind == LaunchState::Kind::Arrangement) continue;
        LaunchAck ack;
        ack.track = n.id.n;
        ack.epoch = skipped.handEpoch;
        ack.action = static_cast<std::uint8_t>(LaunchLogEntry::Action::Arrangement);
        ack.stream = skipped.handAt - n.timelineShift;
        ack.key = ack.stream + n.timelineShift;  // as heard (LaunchSlot::key)
        ack.returned = true;
        ack.generation = skipped.generation;
        if (!acks_[Side::Callback]->push(ack))
            faults.returnsDropped.fetch_add(1, std::memory_order_relaxed);
        any = true;
    }
    if (any) notifyMain();
}

}  // namespace supple::engine::detail
