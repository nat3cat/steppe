// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine's renderer thread (ADR-0012, supple/engine/realtime.h): epoch
// relocation, its wakes and deadlines, plan adoption and its loop.
#include "playback/engine_impl.h"
#include "playback/plan_process.h"
#include "playback/plan_streams.h"
#include "playrate/rate_sources.h"
#include "realtime/realtime_internal.h"
#include "supple/engine/bench_probe.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>

#include "playback/plan.h"
#include "rack/rack_process.h"
#include "supple/base/rt.h"

namespace supple::engine {

std::uint64_t Engine::Impl::relocate(std::uint64_t previous, TransportSnapshot& t) {
    ExecutorState& rx = exec(Executor::Renderer);
    // The newest epoch with its own seek, loop and play request (never a
    // loop, seek or stop of a later epoch paired with this one). Bounded like
    // the callback's read: the renderer is its plugins' audio thread, so it
    // never waits for the main thread to finish a write. A write in progress
    // leaves this pass without relocating (the epoch still differs from
    // `seen`, so the loop tries again after publication wakes it), and
    // `t` as it was.
    if (!readTransport(t, kRendererTransportTries)) return previous;
    const std::uint64_t epoch = t.epoch;
    // Waits, bounded by `safety`, for the callback to enter `epoch` (it wakes
    // the renderer as it does) or for the renderer's quit. Under the tests'
    // patient switch the wait ends only at those wakes, so a missed wake
    // hangs a threaded test instead of costing a timeout.
    const auto awaitEntered = [&](std::chrono::steady_clock::duration safety) {
        const auto deadline = std::chrono::steady_clock::now() + safety;
        const bool patient =
            shared_.testHooks.patientRelocateForTests_.load(std::memory_order_relaxed);
        for (;;) {
            const auto event = shared_.rendered.rendererEvent_.load(std::memory_order_acquire);
            if (shared_.played.rtEpochSeen_.load(std::memory_order_acquire) >= epoch ||
                shared_.shutdown.rendererQuit_.load())
                return;
            if (patient)
                rt::wait(shared_.rendered.rendererEvent_, event);
            else if (!rt::waitUntil(shared_.rendered.rendererEvent_, event, deadline))
                return;
        }
    };
    // What it applied ahead of the listener in `previous`: the frames heard
    // there are final once the callback has entered the new epoch, so it waits
    // for that here on a seek as well (bounded, as for a pause below); a
    // manual backend's callback runs only when its caller says, so its count
    // is final already. Only its own nodes: on a split plan the live ones are
    // the callback's, which writes their records as it adopts a plan
    // (carryLaunchUndos), and the renderer takes back only its own
    // (takeBackNodes, class 0).
    const bool undos =
        rx.plan_ &&
        std::any_of(rx.plan_->nodes.begin(), rx.plan_->nodes.end(), [&](const detail::Node& n) {
            return (!rx.plan_->split || !n.live) && n.launchUndos && n.launchUndos->count > 0;
        });
    // (a) The heard end of `previous` (leaveEpoch does the rest, real-time;
    // this wait is why it is not).
    LeaveArgs args{.executor = Executor::Renderer, .left = previous, .undos = undos};
    if (t.seekSeq != rx.seekSeen_) {
        if (undos && start_.midiSource_->ownsThread() &&
            !shared_.launch.testHooks.rendererLeavesLate.load(std::memory_order_relaxed))
            awaitEntered(rendererSafetyTimeout());
    } else {
        // Paused: resume where the listener is. Once the callback has seen
        // the new epoch it plays nothing older, so its position is final. (A
        // manual backend's callback runs only when its caller says.)
        //
        // This takes rtPos_ only while rtPosEpoch_ is still `previous`, which
        // holds because rtPosEpoch_ is written where the callback *plays*
        // frames (pullAhead, liveRender) and the callback cannot hold a chunk
        // of the new epoch before this relocation produced one: there is one
        // chunk producer and the epoch flush in pullAhead. If that ever
        // changes, the fallback (rx.epochStart_, where the renderer's epoch began)
        // would jump playback back by up to the render-ahead span.
        if (start_.midiSource_->ownsThread())
            awaitEntered(t.want ? rendererSafetyTimeout() : std::chrono::seconds(1));
        args.heardAt = playedPosition(previous, rx.epochStart_);
    }
    // Where hearing ended in the epoch left: the callback's end once it has
    // left it; with a manual backend, whose callback runs only when told,
    // what it consumed is final already. Unknown (the wait timed out, or the
    // test hook): settled once the callback's end is known, nothing applied
    // or taken back until then (settleLeave).
    if (shared_.launch.testHooks.rendererLeavesLate.load(std::memory_order_relaxed))
        args.heard = std::nullopt;
    else if (!start_.midiSource_->ownsThread())
        args.heard = playedStream(previous);
    else
        args.heard = shared_.launch.heardEnd(previous);
    leaveEpoch(rx, t, args);
    return epoch;
}

void Engine::Impl::wakeRenderer() SUPPLE_RT {
    if (!start_.options_.anticipative) return;
    shared_.rendered.rendererEvent_.fetch_add(1, std::memory_order_release);
    rt::wake(shared_.rendered.rendererEvent_);
}

void Engine::Impl::wakeRendererConsumed() SUPPLE_RT {
    // Publish even unchanged consumption: this callback may have freed only
    // obsolete chunks while stopped or prerolling. Those slots must participate
    // in the same seq-cst store/load handshake as played frames.
    shared_.played.rtStream_.store(shared_.played.rtStream_.load(std::memory_order_relaxed));
    const auto target = shared_.rendered.rendererWakeAt_.load();
    if (target == INT64_MAX || playedStream(callback().rtEpoch_) < target) return;
    auto expected = target;
    if (shared_.rendered.rendererWakeAt_.compare_exchange_strong(expected, INT64_MAX))
        wakeRenderer();
}

std::chrono::steady_clock::time_point Engine::Impl::rendererDeadline(
    std::chrono::steady_clock::time_point now, std::chrono::steady_clock::time_point idleNext,
    bool idleWork, std::chrono::steady_clock::duration safetyTimeout) {
    const auto safety = now + safetyTimeout;
    return idleWork ? std::min(idleNext, safety) : safety;
}

std::chrono::steady_clock::time_point Engine::Impl::stoppedRenderDeadline(
    std::chrono::steady_clock::time_point next, std::chrono::steady_clock::time_point last,
    bool requested) {
    return requested ? std::min(next, last + std::chrono::milliseconds(1)) : next;
}

std::chrono::steady_clock::duration Engine::Impl::rendererSafetyTimeout() const {
    const ExecutorState& rx = exec(Executor::Renderer);
    if (rx.playing_ && rx.plan_ && !shared_.rendered.hold_.load(std::memory_order_acquire) &&
        (!rx.plan_->split || rx.plan_->feedsCallback()))
        return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(
                0.5 *
                static_cast<double>(shared_.rendered.primeAhead_.load(std::memory_order_relaxed)) /
                start_.config_.sampleRate));
    return std::chrono::seconds(1);
}

std::int64_t Engine::Impl::rendererSpaceTarget(std::uint64_t epoch) const {
    const ExecutorState& rx = exec(Executor::Renderer);
    if (!rx.playing_ || !rx.plan_ || shared_.rendered.hold_.load(std::memory_order_acquire) ||
        rx.stream_ >= shared_.rendered.holdFrom_.load(std::memory_order_acquire) ||
        (rx.plan_->split && !rx.plan_->feedsCallback()))
        return INT64_MAX;
    // The horizon allows another whole render block once ahead < primeAhead_.
    auto target = rx.stream_ - shared_.rendered.primeAhead_.load(std::memory_order_acquire) + 1;
    const auto requireSlot = [&](const detail::ChunkRing& ring) {
        const auto w = ring.write.load(std::memory_order_relaxed);
        const auto r = ring.read.load(std::memory_order_acquire);
        if (w - r <= ring.mask) return;
        const auto& front = ring.chunks[r & ring.mask];
        // Old epochs are dropped by the next callback, even without playback.
        target = std::max(target, front.epoch == epoch ? front.stream + front.frames : 0);
    };
    if (rx.plan_->split) {
        for (const auto& ring : rx.plan_->frontierRings) requireSlot(*ring);
    } else {
        requireSlot(rx.plan_->rateOutput ? *rx.plan_->rateOutput : *start_.ring_);
    }
    for (const auto& ring : rx.plan_->recordRings) requireSlot(*ring);
    return target;
}

bool Engine::Impl::rendererHasRoom(std::uint64_t epoch) const {
    const ExecutorState& rx = exec(Executor::Renderer);
    // Read consumption first, including after arming a callback wake.
    const auto played = playedStream(epoch);
    if (!rx.playing_ || !rx.plan_ || shared_.rendered.hold_.load(std::memory_order_acquire) ||
        rx.stream_ >= shared_.rendered.holdFrom_.load(std::memory_order_acquire) ||
        rx.stream_ - played >= shared_.rendered.primeAhead_.load(std::memory_order_acquire))
        return false;
    for (const auto& ring : rx.plan_->recordRings)  // recorded masters
        if (!ring->slot()) return false;
    if (rx.plan_->split) {
        if (!rx.plan_->feedsCallback()) return false;
        for (const auto& ring : rx.plan_->frontierRings)
            if (!ring->slot()) return false;
        return true;
    }
    return (rx.plan_->rateOutput ? rx.plan_->rateOutput->slot() : start_.ring_->slot()) != nullptr;
}

// The anticipation thread: renders the session ahead of the callback, a block at
// each pass, until the engine stops.
class Engine::Impl::RenderLoop {
  public:
    RenderLoop(Impl& engine, std::uint64_t epoch) : e_(engine), seen_(epoch) {}
    void run();

  private:
    using Clock = std::chrono::steady_clock;

    void pass();
    // Sleeps until the renderer's event moves from what this pass read before
    // every predicate (so no wake since is missed), or `most` passes.
    void await(Clock::duration most) const {
        rt::waitUntil(e_.shared_.rendered.rendererEvent_, event_, Clock::now() + most);
    }
    // The main thread is halfway through a transport change: it wakes the
    // renderer when done, and at real-time priority a spin here could keep it
    // from getting there.
    void awaitTransportWrite() const { await(std::chrono::milliseconds(1)); }

    using PassStep = Shared::TestHooks::PassStep;
    void step(PassStep at) const {
        const auto& hook = e_.shared_.testHooks.rendererStep;
        if (hook.call) hook.call(hook.context, at);
    }
    // The epoch it has gone to is the callback's to play from here on, and the main thread's to
    // read: where it starts, and what has been rendered of it.
    void publishPlaced();
    void followCallback();
    // The loop asked for since the epoch began, from the frame it renders next.
    void takeLoop();
    // Where it goes on after `n` frames to `pos`; a loop's wrap is noted.
    void moveOn(std::int64_t pos, std::uint32_t n) {
        const bool wrapped = pos != rx_.pos_ + n;
        rx_.pos_ = pos;
        rx_.stream_ += n;
        if (wrapped) rx_.wrappedAt_ = rx_.stream_;
    }
    // The plan to run in this pass's transport (plan_, queuedRate_). False while
    // a seek's is not here yet.
    bool pickPlan();
    bool adoptable();
    void adoptPlan();
    void runStopped();
    bool blockRequested() const;
    // Whether plan_ waits for the renderer to reach its handover frame.
    bool planAhead() const {
        return queuedRate_ && plan_ && plan_->hand.epoch == seen_ && plan_->rateSeekSequence == 0 &&
               plan_->hand.at > rx_.stream_;
    }
    bool awaitRoom();
    bool heldForLaunch();
    void takeFree();  // the plug-ins and modules that the callback has let go of
    bool heldByLive();
    void render();
    // What the plan has played, `n` frames, into the chunks of this block from frame `at` on, and
    // then those chunks to the callback.
    void fillChunks(std::uint32_t at, std::uint32_t n, bool ok);
    void fill(detail::Chunk& c, const detail::Stereo& from, std::uint32_t at, std::uint32_t n,
              bool ok) const;
    void publishChunks();
    detail::ChunkRing& outputRing() {
        return rx_.plan_->rateOutput ? *rx_.plan_->rateOutput : *e_.start_.ring_;
    }

    Impl& e_;
    ExecutorState& rx_ = e_.exec(Executor::Renderer);
    const std::uint32_t block_ = e_.start_.options_.renderBlock;
    std::uint64_t seen_;            // the epoch it renders
    std::uint64_t placed_ = seen_;  // the last one it has published (publishPlaced)

    // This pass's.
    std::uint32_t event_ = 0;
    std::int64_t ahead_ = 0;  // the horizon
    // The transport it acts on, read whole: replaced by the one a relocation
    // takes, so that its play request is always that of its epoch (a stop is
    // never acted on without the pause's epoch).
    TransportSnapshot control_;
    detail::Plan* plan_ = nullptr;
    bool queuedRate_ = false;  // plan_ comes from the rate queue

    // Blocks while stopped, at the device's pace: the next, and the last.
    const Clock::duration blockTime_ = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(static_cast<double>(block_) / e_.start_.config_.sampleRate));
    Clock::time_point idleNext_ = Clock::now();
    Clock::time_point idleLast_ = idleNext_ - std::chrono::milliseconds(1);
    bool idleWork_ = false;
    std::optional<Clock::time_point> liveUntil_;  // heldByLive's patience
};

void Engine::Impl::rendererLoop(std::uint64_t firstEpoch) { RenderLoop(*this, firstEpoch).run(); }

void Engine::Impl::RenderLoop::run() {
    for (;;) {
        event_ = e_.shared_.rendered.rendererEvent_.load(std::memory_order_acquire);
        if (e_.shared_.shutdown.rendererQuit_.load(std::memory_order_acquire)) break;
        pass();
    }
    // The renderer is its plugins' audio thread: stop them here.
    e_.letGo(rx_, rx_.plan_ ? &rx_.plan_->rendererModules : nullptr);
    rx_.playing_ = false;
    e_.shared_.played.reportedPlaying_.store(false);
    e_.shared_.shutdown.shutDown_.store(true);
    e_.notifyMain();
}

void Engine::Impl::RenderLoop::pass() {
    step(PassStep::Begins);
    auto& rendered = e_.shared_.rendered;
    // Read after the event: a raise since moves the event, so the waits below
    // do not sleep through it.
    ahead_ = rendered.primeAhead_.load(std::memory_order_acquire);
    rendered.rendererWakeAt_.store(INT64_MAX);
    // Held only while its leave is pending and it waits below: a wake
    // (awaitRendered's) leaves it held until it renders or relocates, and a
    // settled leave (a stop, a relocation) ends it.
    if (!e_.shared_.launch.pending())
        rendered.rendererLaunchHeld_.store(false, std::memory_order_release);
    rendered.rendererAgainHeld_.store(false, std::memory_order_release);
    if (rx_.playing_ && rx_.plan_ && rx_.plan_->split && !rx_.plan_->feedsCallback() &&
        placed_ == seen_)
        followCallback();
    if (!e_.readTransport(control_, kRendererTransportTries) || !pickPlan())
        return awaitTransportWrite();
    step(PassStep::Picked);
    const std::uint64_t began = seen_;
    takeLoop();
    adoptPlan();
    if (e_.shared_.xport.epoch_.load(std::memory_order_acquire) != seen_)
        seen_ = e_.relocate(seen_, control_);
    // The plan made for an epoch is published before it. This pass may have looked for one before
    // both, the next one looks again: only then can the epoch be played.
    if (seen_ != began) return;
    if (rx_.plan_ && rx_.plan_->rateEnabled && rx_.plan_->seekSequence != rx_.seekSeen_)
        return awaitTransportWrite();
    publishPlaced();
    // If a newer relocation is still pending, keep playing the old
    // epoch until we can take its replacement as a whole.
    if (control_.epoch == seen_ && control_.want != rx_.playing_) {
        e_.transition(rx_, control_.want);
        e_.shared_.played.reportedPlaying_.store(rx_.playing_);
        e_.notifyMain();
    }
    const bool held = rendered.hold_.load(std::memory_order_acquire);
    if (held) rendered.holdSeen_.store(true, std::memory_order_release);
    idleWork_ = !rx_.playing_ && rx_.plan_ && !held && !rx_.plan_->rendererNodes.empty();
    if (idleWork_) runStopped();
    if (!awaitRoom() || heldForLaunch() || heldByLive()) return;
    if (const auto& hook = e_.shared_.testHooks.rendererUnheld; hook.call) hook.call(hook.context);
    render();
}

void Engine::Impl::RenderLoop::publishPlaced() {
    auto& rendered = e_.shared_.rendered;
    if (placed_ == seen_) return;
    step(PassStep::Placed);
    placed_ = seen_;
    rendered.epochStart_.store(rx_.epochStart_);
    rendered.renderedStream_.store(rx_.stream_, std::memory_order_release);
    rendered.epochDone_.store(seen_, std::memory_order_release);
}

void Engine::Impl::RenderLoop::followCallback() {
    // Everything is live: nothing to render. Stay one render-ahead span past
    // what the callback played, so that a plan giving the renderer work takes
    // over where it can still render ahead (the usual edit horizon), not back at
    // the epoch's start. Advanced like rendering would (stream and timeline
    // together, through the loop), before the adoption: the callback may have
    // run far since the last pass.
    detail::Plan& p = *rx_.plan_;
    std::int64_t target = (e_.playedStream(seen_) + ahead_ + 63) / 64 * 64;
    detail::Plan* pending = nullptr;
    if (e_.shared_.handoff.ratePlanRequests_.peek(pending) && pending->hand.epoch == seen_ &&
        pending->rateSeekSequence == 0 && pending->hand.at >= rx_.stream_)
        target = std::min(target, pending->hand.at);
    for (std::int64_t left = target - rx_.stream_; left > 0;) {
        auto k = detail::rateUntil(
            p, rx_.pos_, static_cast<std::uint32_t>(std::min<std::int64_t>(left, p.block)),
            rx_.loop_, NodeClass::Rendered);
        // The launch queue still hears from this executor: its horizon, and
        // that it has nothing of an applied launch.
        k = e_.shared_.launch.switchesAt(p, NodeClass::Rendered, seen_, rx_.stream_, k,
                                         Side::Renderer);
        if (k == 0) break;
        moveOn(advance(p, rx_.loop_, rx_.pos_, k, NodeClass::Rendered), k);
        left -= k;
    }
    e_.shared_.rendered.renderedStream_.store(rx_.stream_, std::memory_order_release);
}

void Engine::Impl::RenderLoop::takeLoop() {
    auto& xport = e_.shared_.xport;
    const TransportSnapshot& t = control_;
    if (t.epoch != seen_) return;          // it comes with the relocation
    if (t.startLoopSeq > rx_.loopSeen_) {  // changed before anything of the epoch played
        rx_.loop_ = t.startLoop;
        rx_.loopSeen_ = t.startLoopSeq;
    }
    if (t.loopSeq != rx_.loopSeen_) {
        rx_.loopSeen_ = t.loopSeq;
        // What the callback has still to play was rendered under the loop before:
        // it stands if neither has an end in it, or where a chain running ahead
        // of the song has followed it. (A plan with a playrate has its loop in its
        // timelines, which only a seek prepares.)
        const std::int64_t heard = e_.playedStream(seen_);
        const std::int64_t unheard = std::max<std::int64_t>(0, rx_.stream_ - heard);
        const std::int64_t from = rx_.pos_ - unheard;
        const std::int64_t to =
            rx_.pos_ + std::max<std::int64_t>(rx_.plan_ ? rx_.plan_->loopReach : 0, 1);
        const bool fits =
            !(rx_.plan_ && rx_.plan_->rateEnabled) &&
            (!rx_.plan_ || rx_.plan_->takesLoop(rx_.pos_, false, unheard)) &&
            (rx_.stream_ == 0 || (rx_.wrappedAt_ <= heard && !rx_.loop_.endsWithin(from, to) &&
                                  !t.loop.endsWithin(from, to)));
        if (fits && xport.loopMoves_.push({seen_, t.loopSeq, rx_.stream_, t.loop})) {
            rx_.loop_ = t.loop;
            if (rx_.plan_) detail::askAgain(*rx_.plan_, NodeClass::Rendered);
        } else {
            e_.refuseLoop(Side::Renderer, t.loopSeq);
        }
    }
    xport.loopSeen_.store(t.loopSeq, std::memory_order_release);
}

bool Engine::Impl::RenderLoop::pickPlan() {
    auto& handoff = e_.shared_.handoff;
    const auto scheduling = [&] {
        return e_.shared_.rate.rateScheduling_.load(std::memory_order_acquire);
    };
    plan_ = handoff.latestPlan_.load(std::memory_order_acquire);
    queuedRate_ = false;
    if (scheduling()) {
        while (!queuedRate_ && handoff.ratePlanRequests_.peek(plan_)) {
            if (plan_->hand.epoch >= control_.epoch) {
                queuedRate_ = true;
            } else {
                e_.missedEpoch(*plan_);
                handoff.ratePlanRequests_.consume();
            }
        }
        if (!queuedRate_) plan_ = rx_.plan_;
    }
    // (Asked again: the first rate plan may have come since.)
    if (!scheduling() || control_.seekSeq == rx_.seekSeen_ ||
        (plan_ && plan_->rateSeekSequence == control_.seekSeq))
        return true;
    // A seek made while no plan had a playrate has none of its own, and one made since for where it
    // went is the next here. The renderer goes there first and takes that one in its next pass.
    if (!queuedRate_ || plan_->rateSeekSequence != 0 || plan_->hand.epoch != control_.epoch)
        return false;
    plan_ = rx_.plan_;
    queuedRate_ = false;
    return true;
}

bool Engine::Impl::RenderLoop::adoptable() {
    if (plan_ == rx_.plan_ || e_.shared_.handoff.planHandoffs_.free() == 0) return false;
    if (!plan_) return true;
    if (!plan_->rateEnabled && control_.seekSeq < plan_->seekSequence) return false;
    if (plan_->generation == e_.shared_.rate.rateReseekGeneration_.load(std::memory_order_acquire))
        return false;
    if (plan_->rateSeekSequence != 0) {
        if (control_.seekSeq < plan_->rateSeekSequence || control_.epoch < plan_->hand.epoch)
            return false;
    } else if (rx_.playing_) {
        // On the rate timeline's grid, and past what its sources still read.
        if (plan_->rateEnabled && rx_.stream_ % 64 != 0) return false;
        if (rx_.plan_ && rx_.plan_->rateEnabled && rx_.pos_ < rx_.plan_->rateSafeDevice)
            return false;
    }
    if (!plan_->rateEnabled) return true;
    // Its timelines wrap by the loop asked for before it was published: the next
    // pass takes that one first.
    if (e_.shared_.xport.loop_.request.load(std::memory_order_relaxed) != control_.loopSeq)
        return false;
    const auto ready =
        detail::rateAdoption(*plan_, rx_.plan_, rx_.stream_, control_.epoch, control_.want);
    if (ready == detail::RateAdoption::Reseek) e_.askReseek(*plan_);
    return ready == detail::RateAdoption::Ready;
}

void Engine::Impl::RenderLoop::takeFree() {
    detail::claimRackModules(rx_.plan_->rendererModules, &rx_.processing_);
    e_.startFree(rx_.processing_, &rx_.plan_->rendererInstances, &rx_.processing_);
}

void Engine::Impl::RenderLoop::adoptPlan() {
    if (!adoptable()) {
        if (rx_.plan_) takeFree();
        return;
    }
    // Both halves follow the callback's real-time rules. The relocation between
    // them, when the epoch moved, may wait for the callback's epoch
    // acknowledgement; source/graph preparation never belongs to either half.
    AdoptArgs args{.executor = Executor::Renderer, .epoch = seen_, .queuedRate = queuedRate_};
    detail::Plan* const previous = e_.adoptSwap(rx_, plan_, args);
    if (!plan_) return;
    if (e_.shared_.xport.epoch_.load(std::memory_order_acquire) != seen_) {
        seen_ = e_.relocate(seen_, control_);
        step(PassStep::Placing);
    }
    // The callback's nodes have yet to leave the epoch before, and what was carried is theirs.
    if (placed_ != seen_) plan_->hand.state = false;
    args.epoch = seen_;
    e_.adoptSettle(rx_, *plan_, previous, args);
}

bool Engine::Impl::RenderLoop::blockRequested() const {
    return idleWork_ && std::any_of(rx_.plan_->rendererInstances.begin(),
                                    rx_.plan_->rendererInstances.end(), [](host::Instance* in) {
                                        return in->processRequested() || in->needsAudioFlush();
                                    });
}

void Engine::Impl::RenderLoop::runStopped() {
    // The renderer's plugins keep running at the device's pace (nothing plays):
    // they load files, answer their editors and ring out as hosts run them.
    // Early requested blocks are at least 1 ms apart, even when a plug-in
    // requests the next block from inside process().
    const auto now = Clock::now();
    if (now < stoppedRenderDeadline(idleNext_, idleLast_, blockRequested())) return;
    // What plays from here is asked for, so that a start finds it.
    (void)detail::streamsReady(*rx_.plan_, rx_.pos_, block_, NodeClass::Rendered, &rx_.loop_);
    const auto patchSequence = e_.shared_.handoff.patchSeq_.load(std::memory_order_acquire);
    if (!detail::processRendererBlock(e_.start_.workers_.get(), *rx_.plan_, rx_.pos_, block_,
                                      &rx_.processing_, &rx_.loop_, false)) {
        e_.shared_.counters.processErrors_.fetch_add(1);
        e_.notifyMain();
    }
    e_.releaseQuarantined(rx_);
    e_.publishPluginOutputs(*rx_.plan_, Side::Renderer,
                            {seen_, rx_.pos_, rx_.stream_, patchSequence, false});
    // An early block replaces the next regular block; repeated requests must not
    // push its deadline ever farther ahead.
    idleNext_ =
        now < idleNext_ ? now + blockTime_ : std::max(idleNext_, now - 4 * blockTime_) + blockTime_;
    idleLast_ = Clock::now();
}

bool Engine::Impl::RenderLoop::awaitRoom() {
    if (e_.rendererHasRoom(seen_)) return true;
    auto& rendered = e_.shared_.rendered;
    auto target = e_.rendererSpaceTarget(seen_);
    if (planAhead()) target = std::min(target, std::max<std::int64_t>(0, plan_->hand.at - ahead_));
    rendered.rendererHeldAtEvent_.store(event_);
    rendered.rendererWakeAt_.store(target);
    // Seq-cst arm/stream handshake: either this observes consumption
    // before arming, or the callback observes the arm after publishing
    // consumption (and ring slots). No callback wakes below threshold.
    if (e_.rendererHasRoom(seen_) ||
        (planAhead() && e_.playedStream(seen_) + ahead_ >= plan_->hand.at))
        return false;
    const auto idleDue = stoppedRenderDeadline(idleNext_, idleLast_, blockRequested());
    rt::waitUntil(rendered.rendererEvent_, event_,
                  rendererDeadline(Clock::now(), idleDue, idleWork_, e_.rendererSafetyTimeout()));
    return false;
}

bool Engine::Impl::RenderLoop::heldForLaunch() {
    auto& rendered = e_.shared_.rendered;
    detail::LaunchQueue& launch = e_.shared_.launch;
    const std::int64_t end = rx_.stream_ + block_;
    // Its leave of the epoch before still waits for the callback's end and a
    // launch of this epoch it has not switched falls in the next block: it waits
    // for the callback's next cycle, which records that end and wakes it. Should
    // the wait outlast what it has rendered ahead while playing, the callback
    // plays silence for the frames it lacks and counts an anticipation miss (the
    // capture is not as heard); the launch still switches at its frame.
    // (Read before it decides: an entry after this read either settles the leave
    // or makes awaitRendered wait for another look.)
    const std::uint64_t entered = launch.entered();
    if (launch.heldByLeave(*rx_.plan_, seen_, rx_.stream_, end)) {
        rendered.rendererHeldEntered_.store(entered, std::memory_order_release);
        rendered.rendererLaunchHeld_.store(true, std::memory_order_release);
        await(e_.rendererSafetyTimeout());
        return true;
    }
    rendered.rendererLaunchHeld_.store(false, std::memory_order_release);
    // A launch taken back at a relocation, placed again in this epoch at a frame
    // the main thread worked out as it relocated: held before its first frame
    // until it is placed there, while the callback still has rendered frames to
    // play (it wakes this as it plays them all); else given up, counted, and
    // placed later.
    if (!launch.heldForAgain(*rx_.plan_, seen_, end, false)) return false;
    if (rx_.stream_ > 0 && e_.playedStream(seen_) < rx_.stream_) {
        // Held first, then armed (awaitRendered reads them the other way round),
        // with the callback's wake at what it has left.
        rendered.rendererHeldAtEvent_.store(event_);
        rendered.rendererAgainHeld_.store(true);
        rendered.rendererWakeAt_.store(rx_.stream_);
        // Seq-cst arm/stream handshake, as for room above.
        if (e_.playedStream(seen_) < rx_.stream_) {
            await(e_.rendererSafetyTimeout());
            return true;
        }
        rendered.rendererAgainHeld_.store(false, std::memory_order_release);
    }
    (void)launch.heldForAgain(*rx_.plan_, seen_, end, true);
    return false;
}

// An edit beside a start gives the renderer what the live region has yet to let go of, in its next
// cycle. The epoch waits for that: up to the horizon would be rendered without it meanwhile. (A
// device that has stopped calling plays nothing, whatever is rendered. A manual one calls when its
// owner says.)
bool Engine::Impl::RenderLoop::heldByLive() {
    auto& held = e_.shared_.rendered.rendererOwnerHeld_;
    const void* const live = &e_.exec_[std::size_t(Executor::Live)].processing_;
    const auto lives = [live](const auto* in) { return in->owner() == live; };
    const auto cycles =
        static_cast<std::int64_t>(e_.shared_.played.cycles_.load(std::memory_order_acquire));
    const detail::Plan& p = *rx_.plan_;
    const bool holds = rx_.stream_ == 0 && (std::ranges::any_of(p.rendererInstances, lives) ||
                                            std::ranges::any_of(p.rendererModules, lives));
    const auto now = Clock::now();
    if (!holds)
        liveUntil_.reset();
    else if (!liveUntil_)
        liveUntil_ = now + e_.rendererSafetyTimeout();
    const bool waits = holds && (now < *liveUntil_ || !e_.start_.midiSource_->ownsThread());
    held.store(waits ? cycles : -1, std::memory_order_release);
    if (waits)
        await(std::chrono::milliseconds(1));
    else if (rx_.stream_ == 0)
        takeFree();  // what it let go of since this pass began plays from the first block on
    return waits;
}

void Engine::Impl::RenderLoop::render() {
    detail::Plan& p = *rx_.plan_;
    auto frames = block_;
    if (plan_ != &p && planAhead())
        frames = static_cast<std::uint32_t>(
            std::min<std::int64_t>(frames, plan_->hand.at - rx_.stream_));
    if (plan_ != &p && plan_ && plan_->rateEnabled && rx_.stream_ % 64 != 0)
        frames = std::min(frames, static_cast<std::uint32_t>(64 - rx_.stream_ % 64));
    // A chunk ends where the transport goes back in its loop, and at a launch. In between, what
    // plays begins its own passes wherever it gets there: each is a piece of the chunk, since a
    // ring has room for a number of chunks, and in a short loop such starts can lie close together.
    auto& diskHeld = e_.shared_.rendered.rendererDiskHeld_;
    std::uint32_t done = 0;
    for (bool ends = false; done < frames && !ends;) {
        const std::uint32_t piece =
            detail::rateUntil(p, rx_.pos_, frames - done, rx_.loop_, NodeClass::Rendered);
        const std::uint32_t n = e_.shared_.launch.switchesAt(p, NodeClass::Rendered, seen_,
                                                             rx_.stream_, piece, Side::Renderer);
        if (n == 0) break;  // the next pass holds
        if (!detail::streamsReady(p, rx_.pos_, n, NodeClass::Rendered, &rx_.loop_)) {
            if (done > 0) break;
            // The next page the disk brings wakes it (prepareDisk).
            diskHeld.store(true, std::memory_order_release);
            return await(e_.rendererSafetyTimeout());
        }
        const auto patchSequence = e_.shared_.handoff.patchSeq_.load(std::memory_order_acquire);
        const bool ok = [&] {
            BenchProbe::Timer timer(e_.start_.options_.benchProbe, false, n);
            return detail::processRendererBlock(e_.start_.workers_.get(), p, rx_.pos_, n,
                                                &rx_.processing_, &rx_.loop_);
        }();
        if (!ok) {
            e_.shared_.counters.processErrors_.fetch_add(1);
            e_.notifyMain();
        }
        e_.releaseQuarantined(rx_);
        e_.publishPluginOutputs(p, Side::Renderer, {seen_, rx_.pos_, rx_.stream_, patchSequence});
        fillChunks(done, n, ok);
        // What it just rendered, at the coordinates it has in the chunk. The reader holds these
        // back until the callback has played them.
        if (ok && e_.shared_.outputs.meters_)
            pushMeters(*e_.shared_.outputs.meters_, p, p.rendererMeterNodes, seen_, rx_.stream_, n,
                       true);
        const std::int64_t from = rx_.pos_;
        moveOn(advance(p, rx_.loop_, from, n, NodeClass::Rendered), n);
        done += n;
        ends = p.rateEnabled || n < piece || rx_.pos_ != from + n;
    }
    if (done == 0) return;
    publishChunks();
    e_.shared_.rendered.renderedStream_.store(rx_.stream_, std::memory_order_release);
    diskHeld.store(false, std::memory_order_release);
}

void Engine::Impl::RenderLoop::fill(detail::Chunk& c, const detail::Stereo& from, std::uint32_t at,
                                    std::uint32_t n, bool ok) const {
    const detail::Plan& p = *rx_.plan_;
    if (ok) {
        std::copy_n(from.l.begin(), n, c.l.begin() + at);
        std::copy_n(from.r.begin(), n, c.r.begin() + at);
    } else {
        std::fill_n(c.l.begin() + at, n, 0.0f);
        std::fill_n(c.r.begin() + at, n, 0.0f);
    }
    if (at == 0) {
        c.epoch = seen_;
        c.start = rx_.pos_;
        c.stream = rx_.stream_;
    }
    c.frames = at + n;
    if (c.timeline.empty()) return;
    for (std::uint32_t i = 0; i <= n; ++i) {
        c.timeline[at + i] = p.rateSample(rx_.pos_ + i);
        c.rates[at + i] = p.rateEnabled ? p.timelines[0]->rate(rx_.pos_ + i - p.outputLatency) : 1.;
    }
}

void Engine::Impl::RenderLoop::fillChunks(std::uint32_t at, std::uint32_t n, bool ok) {
    detail::Plan& p = *rx_.plan_;
    for (const detail::RecordTap& tap : p.recordTaps)
        if (tap.ring >= 0)
            fill(*p.recordRings[static_cast<std::size_t>(tap.ring)]->slot(),
                 detail::recordSignal(p.nodes[tap.node]), at, n, ok);
    if (p.split) {  // the frontier taps, for the callback's live nodes
        for (std::size_t j = 0; j < p.frontier.size(); ++j)
            fill(*p.frontierRings[j]->slot(), detail::edgeSignal(p, p.edges[p.frontier[j]]), at, n,
                 ok);
        return;
    }
    // The device's channels.
    detail::Chunk& c = *outputRing().slot();
    fill(c, p.nodes[p.mainMaster].post, at, n, ok);
    std::array<float*, model::kMaxDeviceOutputs> channels{};
    const std::uint32_t width = std::min<std::uint32_t>(c.width(), 64);
    for (std::uint32_t ch = 0; ch < width; ++ch) channels[ch] = c.channel(ch);
    if (ok)
        detail::writeOutputs(p, channels.data(), width, at, n);
    else
        for (std::uint32_t ch = 2; ch < width; ++ch) std::fill_n(channels[ch] + at, n, 0.0f);
}

void Engine::Impl::RenderLoop::publishChunks() {
    const detail::Plan& p = *rx_.plan_;
    // Recorded masters first: the callback that sees this block's frontier or
    // root chunk then finds their chunk too.
    for (const detail::RecordTap& tap : p.recordTaps)
        if (tap.ring >= 0) p.recordRings[static_cast<std::size_t>(tap.ring)]->publish();
    if (p.split)
        for (std::size_t j = 0; j < p.frontier.size(); ++j) p.frontierRings[j]->publish();
    else
        outputRing().publish();
}

}  // namespace supple::engine
