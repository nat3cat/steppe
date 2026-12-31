// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plan adoption (ADR-0107): how an executor takes a plan, carries what goes on
// sounding, and leaves an epoch.
#include "playback/engine_impl.h"

#include <algorithm>
#include <cassert>

#include "launcher/clip_launch.h"
#include "midi/hardware_midi.h"
#include "playback/item_change.h"
#include "playback/plan.h"
#include "playback/plan_carry.h"
#include "playback/plan_process.h"
#include "playback/route_change.h"
#include "playrate/rate_sources.h"
#include "rack/rack_process.h"
#include "realtime/device_smoothing.h"

namespace supple::engine {

namespace {
// The executor's own rack modules and instances in a plan.
const std::vector<rack::Instance*>& ownModules(const detail::Plan& p, NodeClass cls) SUPPLE_RT {
    return cls == NodeClass::Live       ? p.liveModules
           : cls == NodeClass::Rendered ? p.rendererModules
                                        : p.modules;
}

const std::vector<host::Instance*>& ownInstances(const detail::Plan& p, NodeClass cls) SUPPLE_RT {
    return cls == NodeClass::Live       ? p.liveInstances
           : cls == NodeClass::Rendered ? p.rendererInstances
                                        : p.instances;
}

}  // namespace

void Engine::Impl::adoptShare(std::vector<host::Instance*>& owned,
                              const std::vector<host::Instance*>* next, const void* self,
                              const std::vector<host::Instance*>* handed) SUPPLE_RT {
    // Stop what the new plan no longer gives this executor, keep the rest
    // (lists are sorted; capacity was reserved and checked in load()).
    std::size_t kept = 0;
    for (host::Instance* in : owned) {
        if (next && in->processFault() == host::Instance::ProcessFault::None &&
            std::binary_search(next->begin(), next->end(), in)) {
            owned[kept++] = in;
        } else {
            // Leaving this executor (removed, or moving to the other one):
            // no voice may hang on, e.g. live MIDI notes when monitoring stops.
            // One `handed` over continues where this executor left it (the
            // renderer's, into the live region: it holds no device notes).
            if (!handed || !std::binary_search(handed->begin(), handed->end(), in)) in->reset();
            in->stopProcessing();
            in->setOwner(nullptr);
        }
    }
    owned.resize(kept);  // shrinking never allocates
    if (next)
        for (host::Instance* in : *next) in->forgetRefusal();  // retry with a new plan
    startFree(owned, next, self);
}

void Engine::Impl::startFree(std::vector<host::Instance*>& owned,
                             const std::vector<host::Instance*>* next, const void* self) SUPPLE_RT {
    if (!next) return;
    for (host::Instance* in : *next) {
        // Ours already, quarantined, refused, about to restart, or still owned by the other
        // executor. The other executor may find the same instance free at the
        // same moment (one handed into the live region while a newer plan,
        // stopped or after an fx.move, gives it back to the renderer): the
        // claim is one compare-exchange, so only one of them starts it.
        if (in->processFault() != host::Instance::ProcessFault::None || in->owner() ||
            in->processing() || in->leaving() || !in->claimOwner(self))
            continue;
        if (!in->startProcessing()) {
            // Refused: its stage passes audio through until a plan retries
            // it. It forgets what it holds here, where this executor has just
            // tried to start it: an instance handed over unreset (the
            // renderer's held note) that the callback then restarts must not
            // resume that note when a retry succeeds, untracked, so never ended.
            in->reset();
            if (in->processFault() != host::Instance::ProcessFault::None || in->startUnanswered()) {
                // Quarantined, or a bridge that has not answered by the live
                // deadline: release ownership without counting a start refusal.
                in->setOwner(nullptr);
                continue;
            }
            in->setOwner(&host::Instance::kStartRefused);
            shared_.counters.processErrors_.fetch_add(1);
            notifyMain();
            continue;
        }
        owned.push_back(in);  // within the reserved capacity
    }
}

namespace {
// Those of `owned` that `goes` is true of are stopped, and belong to nobody. Whether there were
// any.
template <class Goes>
bool release(std::vector<host::Instance*>& owned, Goes goes) SUPPLE_RT {
    std::size_t kept = 0;
    for (host::Instance* in : owned) {
        if (!goes(*in)) {
            owned[kept++] = in;
            continue;
        }
        in->stopProcessing();
        in->setOwner(nullptr);
    }
    if (kept == owned.size()) return false;
    owned.resize(kept);  // shrinking never allocates
    return true;
}
}  // namespace

void Engine::Impl::releaseQuarantined(ExecutorState& x) SUPPLE_RT {
    // The count before the faults: a quarantine's count is published after
    // its fault, so one counted after this read is looked at next time.
    const auto errors = shared_.counters.processErrors_.load(std::memory_order_acquire);
    if (errors == x.errorsSeen_) return;
    x.errorsSeen_ = errors;
    if (release(x.processing_, [](const host::Instance& in) SUPPLE_RT {
            return in.processFault() != host::Instance::ProcessFault::None;
        }))
        notifyMain();  // let go: service() may deactivate it now
}

void Engine::Impl::releaseLeaving(ExecutorState& x, const detail::Plan& p,
                                  std::uint32_t frames) SUPPLE_RT {
    if (x.leavingLeft_ > 0 && (x.leavingLeft_ -= frames) <= 0 &&
        release(x.processing_, [](const host::Instance& in) SUPPLE_RT { return in.leaving(); }))
        notifyMain();
    const auto asked = shared_.handoff.leaves_.load(std::memory_order_acquire);
    if (asked != x.leavesSeen_) x.leavingLeft_ = p.smoothFrames;
    x.leavesSeen_ = asked;
}

namespace {
// Small jobs have little work to amortize waking the pool.
constexpr std::size_t kPoolResetsFrom = 16;

struct PoolResets {
    const std::vector<host::Instance*>& owned;
    const std::vector<host::Instance*>* share;   // null: all of them
    const std::vector<host::Instance*>* spared;  // null: none
    alignas(64) std::atomic<std::size_t> next{0};

    bool includes(host::Instance* in) const SUPPLE_RT {
        const auto has = [in](const std::vector<host::Instance*>& list)
                             SUPPLE_RT { return std::binary_search(list.begin(), list.end(), in); };
        return (!share || has(*share)) && !(spared && has(*spared));
    }
};

void resetInProcess(void* context, std::uint32_t) SUPPLE_RT {
    auto& job = *static_cast<PoolResets*>(context);
    detail::drainShared(job.next, job.owned.size(), [&](std::size_t i) SUPPLE_RT {
        host::Instance* in = job.owned[i];
        if (!in->isolated() && job.includes(in)) in->reset();
    });
}

}  // namespace

void Engine::Impl::resetOwned(ExecutorState& x, NodeClass cls, Cut cut) SUPPLE_RT {
    const bool ringOn = cut == Cut::RingOn;
    const auto& owned = x.processing_;
    detail::Plan* plan = x.plan_;
    PoolResets job{owned, plan && cls != NodeClass::All ? &ownInstances(*plan, cls) : nullptr,
                   plan && ringOn ? &plan->heardInstances : nullptr};

    // Use the same graph and helper policy as the following block. Only
    // compare executor identities here. The renderer resets on its own thread.
    detail::TaskGraph* graph = nullptr;
    if (plan && owned.size() >= kPoolResetsFrom) {
        if (&x == &exec_[std::size_t(Executor::Callback)]) graph = plan->graph.get();
        if (&x == &exec_[std::size_t(Executor::Live)]) graph = plan->liveGraph.get();
    }
    auto* live = graph && graph->parallelism > 1
                     ? shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire)
                     : nullptr;
    const bool pooled = live && live->helpers() > 0;
    if (pooled) {
        (void)live->run(*graph, &resetInProcess, &job);
        assert(job.next.load(std::memory_order_relaxed) >= owned.size());
    }
    // Keep bridged calls on the callback and in order under its deadline.
    for (host::Instance* in : owned)
        if ((!pooled || in->isolated()) && job.includes(in)) in->reset();
    if (!plan) return;
    auto owns = [&](host::Instance* in) {
        return in &&
               (in->owner() == &owned ||
                (!in->processing() && std::find(owned.begin(), owned.end(), in) != owned.end()));
    };
    for (auto& node : plan->nodes) {
        // (What rings on keeps its notes; its takes' own were located afresh.)
        if (!inClass(cls, node.live) || (ringOn && node.heard)) continue;
        detail::forEachStage(node, [&](detail::Stage& st) {
            if (!owns(st.instance)) return;
            st.voices.clear();
            st.pendingVoices.clear();
            st.sleeping = false;
        });
        if (node.noteTarget >= 0 &&
            owns(node.chain[static_cast<std::size_t>(node.noteTarget)].instance)) {
            node.held.fill(0);
            node.liveHeld.fill(0);
        }
        for (auto& take : node.takeChains)
            if (take.noteTarget >= 0 &&
                owns(take.chain[static_cast<std::size_t>(take.noteTarget)].instance))
                take.held.fill(0);
    }
}

bool Engine::Impl::recordsPlayback(const detail::Plan* p) const SUPPLE_RT {
    return p && p->recordsPlayback && shared_.recording.recorder_.load() != nullptr;
}

Engine::Impl::Cut Engine::Impl::cutFor(const detail::Plan* p, bool want) const SUPPLE_RT {
    if (!start_.options_.smoothTransport || (want && recordsPlayback(p))) return Cut::Hard;
    return Cut::RingOn;
}

namespace {
// A node that joined the running live region without a continuous handoff, or that somebody is
// heard through only since a cut: its voices, held notes, delays, console and rack restart at
// `pos`, and the plug-ins `owner` (the callback) runs are reset.
void restartJoined(detail::Plan& plan, detail::Node& n, std::int64_t pos,
                   const void* owner) SUPPLE_RT {
    detail::forEachStage(n, [&](detail::Stage& st) {
        st.preserveDryOnLocate = false;
        if (st.instance && st.instance->owner() == owner) st.instance->reset();
        st.voices.clear();
        st.pendingVoices.clear();
        st.sleeping = false;
    });
    n.releaseHeld = false;
    n.releaseLive = false;
    n.held.fill(0);
    n.liveHeld.fill(0);
    detail::locateNode(plan, n, pos, detail::Relocation::Afresh);
    detail::hearRingingIns(plan, n);
}

}  // namespace

void Engine::Impl::relocateOwn(ExecutorState& x, NodeClass cls, Cut cut) SUPPLE_RT {
    detail::Plan& p = *x.plan_;
    detail::forgetPasses(p, cls);
    for (const bool live : {false, true})
        if (inClass(cls, live)) p.ran[live ? 1 : 0] = false;
    if (cut == Cut::Hard)  // nothing fades in
        for (detail::OutputTap& o : p.outputs)
            if (inClass(cls, p.nodes[o.node].live)) o.waits = false;
    for (detail::Node& n : p.nodes) {
        if (!inClass(cls, n.live)) continue;
        const bool ringsOn = cut == Cut::RingOn && n.ringsOn();
        if (cut == Cut::RingOn && n.heard && !ringsOn) {
            // The device's own fade ends what was heard of it, and nothing it holds may be heard
            // beside that.
            detail::forgetPlayed(p, n);
            restartJoined(p, n, x.pos_, &x.processing_);
            continue;
        }
        detail::locateNode(p, n, x.pos_,
                           ringsOn ? detail::Relocation::RingOn : detail::Relocation::Afresh);
        if (cut == Cut::Afresh) detail::smoothRestart(p, n);
    }
    resetOwned(x, NodeClass::All, cut);
    x.rangOn_ = cut == Cut::RingOn;
}

// --- the live region ----------------------------------------------------------------------

void Engine::Impl::adopt(ExecutorState& x, detail::Plan* next, const AdoptArgs& args) SUPPLE_RT {
    detail::Plan* const previous = adoptSwap(x, next, args);
    if (next) adoptSettle(x, *next, previous, args);
}

namespace {
std::int64_t songSample(const detail::Plan& p, std::int64_t pos) SUPPLE_RT {
    return p.rateEnabled ? std::llround(p.timelines[0]->position(pos)) : pos;
}
}  // namespace

detail::Plan* Engine::Impl::adoptSwap(ExecutorState& x, detail::Plan* next,
                                      const AdoptArgs& args) SUPPLE_RT {
    assert(&x == &exec_[static_cast<std::size_t>(args.executor)]);
    const NodeClass cls = nodeClass(args.executor);
    detail::Plan* const previous = x.plan_;
    // The renderer's carry continues into the live share only while playing,
    // and where x.pos_ below stays put: between two unity plans, or into a
    // rate plan at its prepared boundary without a seek (rateAdoption is Ready
    // only at stream == handAt, where rateHandDevice is this renderer's own
    // position). From a rate plan to unity the device coordinate changes.
    const bool continuable =
        args.handsOff() && previous && next && previous->rateEnabled <= next->rateEnabled &&
        x.playing_ &&
        (!next->rateEnabled || (next->rateSeekSequence == 0 && x.stream_ == next->handAt &&
                                x.pos_ == next->rateHandDevice));
    // Where a tempo comes in that leaves the song at its seconds. (The live region takes the plan
    // where the renderer did.)
    if (previous && next && args.executor != Executor::Live)
        detail::takeTempos(
            *next, next->rateEnabled || !previous->rateEnabled
                       ? songSample(*next, next->rateEnabled ? next->rateHandDevice : x.pos_)
                       : songSample(*previous, x.pos_));
    // (a) Carry what this executor ran of the old plan.
    if (previous && next && (!args.splitOnly() || next->split)) {
        if (args.hearsDevice()) detail::carryLiveNotes(*previous, *next, cls == NodeClass::Live);
        // Only this executor knows the loop it will apply at the first
        // window. A different transport epoch invalidates that prediction.
        const LoopRange* loop = nullptr;
        if (args.epoch == next->handEpoch)
            loop = args.executor == Executor::Renderer ? &x.loop_ : &callback().loopC_;
        detail::carryRateSources(*previous, *next, cls, loop, x.playing_ ? x.pos_ : INT64_MIN);
        detail::carryMix(*previous, *next, cls);
        shared_.launch.joinFeeds(*next, cls, args.epoch, args.handsOff() ? x.stream_ : args.stream,
                                 x.wrappedAt_, args.handsOff() ? Side::Renderer : Side::Callback);
        // (The live region has a place in the song once it plays its first block.)
        if (args.executor == Executor::Live ? x.ready_ && wantNow() : x.playing_) {
            detail::smoothItemChanges(*previous, *next, cls, cls, x.pos_);
            detail::carryPast(*previous, *next, cls, cls, x.pos_);
        }
        // A node moving into the live region: the callback may continue it
        // from the handoff, where this renderer stopped, with its voices,
        // delay lines, console state and plug-in state (not reset). Its share
        // of `next` is untouched until the handoff is published (adoptSettle).
        if (continuable) {
            detail::carryMix(*previous, *next, NodeClass::Live, NodeClass::Rendered);
            detail::smoothItemChanges(*previous, *next, NodeClass::Live, NodeClass::Rendered,
                                      x.pos_);
            detail::carryPast(*previous, *next, NodeClass::Live, NodeClass::Rendered, x.pos_);
        }
    }
    if (next && args.handsOff()) next->handContinuable = next->liveCarried = continuable;
    if (next && args.executor == Executor::Live) shared_.launch.takeBackJoined(*next, args.epoch);
    // (b) Its rack modules, then its share of the instances.
    detail::adoptRackModules(previous ? &ownModules(*previous, cls) : nullptr,
                             next ? &ownModules(*next, cls) : nullptr, &x.processing_);
    adoptShare(x.processing_, next ? &ownInstances(*next, cls) : nullptr, &x.processing_,
               continuable ? &next->liveInstances : nullptr);
    // (c) The swap and the rate hand position.
    x.plan_ = next;
    if (next && args.takesRateHand() && next->rateEnabled) x.pos_ = next->rateHandDevice;
    if (next && args.executor == Executor::Live)
        start_.hardwareMidi_->collect(*next, x.pos_, 0, 0, wantNow(), callback().rtEpoch_);
    return previous;
}

void Engine::Impl::adoptSettle(ExecutorState& x, detail::Plan& next, detail::Plan* previous,
                               const AdoptArgs& args) SUPPLE_RT {
    // (d) Locate at the continuation, or leave it to the region's first block.
    if (args.executor == Executor::Callback) {
        // Every node. The first plan starts afresh, as in the live region (placeLive): the pool
        // keeps plug-ins and rack modules for the next engine, with what they held in this one.
        detail::locate(next, x.pos_, !previous);
        if (!previous) resetOwned(x);
    } else if (args.handsOff()) {
        detail::locateClass(next, x.pos_, false, false);
        // The plan's hand position: a rate plan's was prepared (handAt);
        // a unity plan hands over where this renderer is.
        if (next.rateEnabled) {
            if (!x.playing_) x.stream_ = next.handAt;
        } else {
            next.handAt = x.stream_;  // unity handoff, renderer -> callback only
            next.handEpoch = args.epoch;
        }
        if (args.queuedRate) shared_.handoff.ratePlanRequests_.consume();
    } else if (next.split) {
        // Nodes joining the live region continue only from an exact handoff; otherwise what the
        // renderer carried (or left in the instance) belongs elsewhere in time, and the device's
        // own fade ends what was heard of them.
        const auto joined = [&](const detail::Node& n) SUPPLE_RT {
            if (!n.live || args.continuous) return false;
            const detail::Node* const old =
                previous && previous->split ? detail::findNode(*previous, n.id) : nullptr;
            // (One that somebody is heard through only from here on has nothing of theirs to go on
            // with over a cut.)
            return !old || !old->live || (!x.ready_ && n.heard && !n.wasHeard);
        };
        for (detail::Node& n : next.nodes)
            if (joined(n)) detail::forgetPlayed(next, n);
        if (previous && previous->split && (x.ready_ || (x.ringsOn_ && !args.continuous))) {
            detail::locateClass(next, x.pos_, true, false);  // continue at the switch position
            for (detail::Node& n : next.nodes)               // they start afresh
                if (joined(n)) restartJoined(next, n, x.pos_, &x.processing_);
        } else {
            x.ready_ = x.ringsOn_ = false;  // entering the live mode: liveRender takes the position
            // Taken over at the handoff while playing, the renderer's nodes
            // continue with the state it carried (adoptSwap): held notes play
            // on. Otherwise (the first plan, stopped, a seek) the live nodes
            // start afresh.
            x.entered_ = args.continuous;
            if (!args.continuous) {
                next.ran[1] = false;
                // (Until the region has its place they are heard already, and what the renderer had
                // them play is not.)
                for (detail::Node& n : next.nodes)
                    if (joined(n))
                        restartJoined(next, n, x.pos_, &x.processing_);
                    else if (n.live)
                        detail::forEachStage(
                            n, [](detail::Stage& st) { st.preserveDryOnLocate = false; });
                // Let liveRender monitor at the old position while placement
                // is pending. Reset only when the new position is known.
                if (callback().placed_ < callback().rtEpoch_)
                    detail::locateClass(next, x.pos_, true, false);
            }
        }
    }
    if (args.executor == Executor::Live && next.split && previous && previous->split &&
        !args.continuous)
        detail::endLeftIns(next, *previous);
    // (e) Its acknowledgements: the live region's class moves, judged on its
    // old plan (the nodes it carried are the callback's own), then the
    // returns; the renderer's before the callback can see the plan. (Only a
    // carry marks a return, carryLaunch, so a first plan has none.)
    if (args.executor == Executor::Live && previous)
        shared_.launch.ackClassMoves(*previous, args.skipped, next, next.liveCarried, args.epoch,
                                     args.stream);
    shared_.launch.ackReturns(previous, next, args.returnsOf(),
                              args.handsOff() ? Side::Renderer : Side::Callback, args.epoch,
                              args.handsOff() ? x.stream_ : args.stream);
    // (f) Publish its generation. The renderer queues the plan for the
    // callback before it reports the adoption, so a caller of awaitPlan()
    // knows the callback's next cycle takes it.
    if (args.handsOff()) {
        shared_.handoff.planHandoffs_.push(&next);  // space checked before adoption
        shared_.handoff.stoppedGen_.store(next.generation, std::memory_order_release);
        shared_.handoff.handPlan_.store(&next, std::memory_order_release);
        notifyMain();
    } else if (args.executor == Executor::Callback) {
        shared_.handoff.stoppedGen_.store(next.generation, std::memory_order_release);
    } else {
        shared_.handoff.callbackGen_.store(next.generation, std::memory_order_release);
    }
}

void Engine::Impl::leaveEpoch(ExecutorState& x, const TransportSnapshot& t,
                              const LeaveArgs& args) SUPPLE_RT {
    assert(&x == &exec_[static_cast<std::size_t>(args.executor)]);
    const NodeClass cls = nodeClass(args.executor);
    // (b) The leave bookkeeping: what it applied there and the listener did not
    // hear goes back, here at the leave. What it had launched goes on in the epoch it enters.
    if (args.executor == Executor::Renderer && shared_.launch.pending())
        shared_.launch.leaveAgain(args.left, t.epoch);
    else if (args.heard)
        shared_.launch.leave(args.mask(), cls, x.plan_, args.left, t.epoch, *args.heard,
                             args.judges());
    else
        shared_.launch.leavePending(args.left, args.undos);
    if (x.plan_) detail::launchesEnter(*x.plan_, cls, t.epoch);
    // (c) Relocate: to the seek's sample, or where the listener is. The
    // live region places itself once the renderer has placed the epoch
    // (placeLive); until then its position is the old epoch's. Nobody is
    // heard through the renderer's nodes.
    Cut cut = args.executor == Executor::Renderer ? Cut::Hard : cutFor(x.plan_, t.want);
    if (std::exchange(x.silenceSeen_, t.silenceSeq) != t.silenceSeq && cut == Cut::RingOn)
        cut = Cut::Afresh;  // stopped once more: what still sounds ends
    if (args.defersRelocation()) {
        // Its strips ring on from here, also over a second cut before the
        // region is placed. One that waits to continue the renderer's nodes
        // starts them afresh.
        x.ringsOn_ = cut == Cut::RingOn && x.plan_ && x.plan_->split && (x.ready_ || x.ringsOn_);
        x.ready_ = x.entered_ = false;
        if (x.ringsOn_) detail::endSong(*x.plan_, cls);
    } else {
        if (t.seekSeq != x.seekSeen_) {
            x.seekSeen_ = t.seekSeq;
            x.pos_ = t.seekSample;
        } else {
            x.pos_ = args.heardAt;
        }
        if (x.plan_) {
            if (cut == Cut::RingOn) detail::endSong(*x.plan_, cls);
            relocateOwn(x, cls, cut);
        }
    }
    // (d) Publish the epoch it entered, with the loop it begins with. (The renderer does later:
    // RenderLoop::publishPlaced.)
    x.loopSeen_ = t.startLoopSeq;
    x.wrappedAt_ = 0;
    if (args.executor == Executor::Renderer) {
        shared_.rendered.rendererLaunchHeld_.store(
            false, std::memory_order_release);  // re-decided from here
        x.epochStart_ = x.pos_;
        x.stream_ = 0;
        x.loop_ = t.startLoop;
    } else if (args.executor == Executor::Callback) {
        // Its meter coordinates. With no anticipation it is both renderer and
        // player, so what it processes is what is heard; the anticipative path
        // keeps these in pullAhead/liveRender.
        callback().rtEpoch_ = t.epoch;
        callback().loopC_ = t.startLoop;
        callback().rateEpochStart_ = double(x.pos_);
        // Its position with it: stopped, nothing else stores it, so a play
        // start's launch clock (launchClock) read the last position played
        // before the stop, and a capture switched on before the first cycle
        // began there; and the reported one, which
        // transport() reads once the epoch is taken (callbackPosition), so a
        // launch or capture made during this cycle does not take the position
        // before a stopped seek.
        shared_.played.reportedPos_.store(x.pos_);
        {
            const Shared::Played::PositionWrite write(shared_.played);
            shared_.played.rtPos_.store(x.pos_, std::memory_order_relaxed);
            shared_.played.rtStream_.store(0, std::memory_order_relaxed);
            shared_.played.rtPosEpoch_.store(callback().rtEpoch_, std::memory_order_release);
        }
        actAsMain(shared_.testHooks.epochTaken);
    } else {
        callback().rtEpoch_ = t.epoch;
        callback().rtOffset_ = 0;
        callback().rtPrimed_ = false;
        callback().rtReprime_ = 0;  // its pre-roll is no miss
        callback().diskGap_ = false;
        callback().loopC_ = t.startLoop;  // the renderer takes the loop with the epoch too
        callback().loopLost_ = false;
        shared_.played.rtEpochSeen_.store(callback().rtEpoch_, std::memory_order_release);
        wakeRenderer();
        notifyMain();
    }
}

void Engine::Impl::transition(ExecutorState& x, bool want) SUPPLE_RT {
    x.playing_ = want;
    // Its non-live nodes: on the in-callback executor, which runs every
    // node, the rendered class (monitored strips play on); the renderer owns
    // nothing else.
    if (want && x.plan_) {
        // What is recorded of it equals the render from here: nothing of what
        // rang on since the last cut.
        if (x.rangOn_ && recordsPlayback(x.plan_)) {
            relocateOwn(x, NodeClass::All, Cut::Hard);
            return;
        }
        detail::locateClass(*x.plan_, x.pos_, false);
        resetOwned(x, &x == &exec_[std::size_t(Executor::Callback)] ? NodeClass::Rendered
                                                                    : NodeClass::All);
    }
}

}  // namespace supple::engine
