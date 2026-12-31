// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One definition of Engine's friend probe shared by all engine tests.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include <supple/base/rt.h>
#include <supple/engine/realtime.h>

#include "playback/engine_impl.h"
#include "playback/plan.h"
#include "realtime/live_workers.h"
#include "recording/recorder.h"

namespace supple::engine {
// A main-thread transport write stalled halfway (preempted after the odd
// sequence store), and the executors' view of the epoch.
struct EngineTestAccess {
    // An executor's own state, without the debug owner-thread check: the tests
    // read it between manual cycles, before start(), or once the executor has
    // handed it over.
    static Engine::Impl::ExecutorState& exec(Engine& e, Executor x) {
        return e.impl_->exec_[static_cast<std::size_t>(x)];
    }
    static const Engine::Impl::ExecutorState& exec(const Engine& e, Executor x) {
        return e.impl_->exec_[static_cast<std::size_t>(x)];
    }
    static void outputConsume(Engine& e, std::uint64_t epoch, std::int64_t stream) SUPPLE_RT {
        e.impl_->callback_.rtEpoch_ = epoch;
        e.impl_->shared_.played.rtStream_.store(stream);
        e.impl_->shared_.played.rtPosEpoch_.store(epoch);
        if (e.impl_->outputAlarm_.reached(epoch, stream)) e.impl_->notifyMain();
    }
    // The callback of an engine that hasn't started gets as far as this.
    static void publishPosition(Engine& e, std::uint64_t epoch, std::int64_t pos,
                                std::int64_t stream) {
        e.impl_->callback_.rtEpoch_ = epoch;
        e.impl_->publishPosition(pos, stream, double(pos), 1);
    }
    static std::optional<std::pair<std::int64_t, std::int64_t>> heard(const Engine& e,
                                                                      std::uint64_t epoch) {
        const auto h = detail::PlaybackView(*e.impl_).heard(epoch);
        return h ? std::optional(std::pair(h->stream, h->pos)) : std::nullopt;
    }
    static std::uint64_t outputSeen(const Engine& e) { return e.impl_->outputAlarm_.seen_; }
    static std::uint64_t outputSerial(const Engine& e) {
        return e.impl_->outputAlarm_.serial_.load();
    }
    static void liveHooks(Engine& e, detail::LiveWorkers::Hooks hooks) {
        e.impl_->shared_.handoff.liveWorkersReady_.store(nullptr);
        e.impl_->start_.liveWorkers_ = std::make_unique<detail::LiveWorkers>(3, hooks);
        e.impl_->shared_.handoff.liveWorkersReady_.store(e.impl_->start_.liveWorkers_.get());
    }
    // For a stepped backend only, between callbacks.
    static unsigned liveDemand(const Engine& e) {
        return e.impl_->start_.liveWorkers_ ? e.impl_->start_.liveWorkers_->demand().level() : 0;
    }
    // The queue of prepared playrate plans full, as when the device has stopped
    // taking them (an in-callback engine between cycles; none may run until
    // it is emptied again). Every load, locate and play is refused meanwhile.
    static void planQueueFull(Engine& e, bool full) {
        auto& queue = e.impl_->shared_.handoff.planHandoffs_;
        detail::Plan* p = nullptr;
        if (full)
            while (queue.push(nullptr)) {
            }
        else
            while (queue.pop(p)) {
            }
    }
    static std::size_t plans(const Engine& e) { return e.impl_->control_.plans_.size(); }
    static std::size_t planCapacity(const Engine& e) { return e.impl_->control_.plans_.capacity(); }
    static bool adopted(const Engine& e) {
        return e.impl_->shared_.handoff.stoppedGen_.load() >= e.impl_->control_.publishedGen_ &&
               (!e.impl_->start_.options_.anticipative ||
                e.impl_->shared_.handoff.callbackGen_.load() >= e.impl_->control_.publishedGen_);
    }
    static bool planReady(const Engine& e) {
        return !e.impl_->start_.ring_ ||
               e.impl_->shared_.handoff.stoppedGen_.load(std::memory_order_acquire) >=
                   e.impl_->control_.publishedGen_;
    }
    static bool rendered(Engine& e, std::int64_t frames) {
        if (!e.impl_->start_.ring_) return true;
        const auto epoch = e.impl_->shared_.xport.epoch_.load();
        const bool playing = e.impl_->shared_.xport.wantPlaying_.load();
        if (e.impl_->shared_.rendered.epochDone_.load() >= epoch &&
            e.impl_->shared_.played.reportedPlaying_.load() == playing &&
            (!playing || e.impl_->shared_.rendered.renderedStream_.load(std::memory_order_acquire) -
                                 e.playedStream(epoch) >=
                             std::min(frames, e.impl_->start_.aheadFrames_)))
            return true;
        e.impl_->wakeRenderer();
        return false;
    }
    static std::size_t pending(const Engine& e) {
        return e.impl_->shared_.handoff.planHandoffs_.size() +
               e.impl_->shared_.handoff.ratePlanRequests_.size();
    }
    template <class Pool>  // detail::RackPool
    static std::size_t rackRetired(const Pool& pool) {
        return pool.retired_.size();
    }
    // Callback-only probe, after its driver's completion acknowledgement.
    static long bypassFade(const Engine& e, model::Id fx) {
        long remaining = 0;
        for (const auto& node :
             e.impl_->exec_[static_cast<std::size_t>(Executor::Callback)].plan_->nodes)
            detail::forEachStage(node, [&](const detail::Stage& stage) {
                if (stage.fx == fx)
                    remaining = std::lround(480 * std::fabs(stage.levels.gate - !stage.bypass));
            });
        return remaining;
    }
    static std::uint32_t launchesQueued(const Engine& e) {
        return e.impl_->shared_.launch.queued();
    }
    static void beforeLaunchCommit(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->launcher_.slotsPending = {hook, context};
    }
    // Runs `hook` there with the launch found in time and not yet committed.
    static void whileLaunchCommits(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->launcher_.slotsReachable = {hook, context};
    }
    // Runs `hook` there after each of its slots is committed.
    static void afterLaunchCommit(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->launcher_.slotCommitted = {hook, context};
    }
    // Runs `hook` in LaunchControl::publish with each slot written and not yet
    // pending (null: none).
    static void whileLaunchWritten(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->launcher_.slotWritten = {hook, context};
    }
    static void wakeRenderer(Engine& e) { e.impl_->wakeRenderer(); }
    // How often the renderer was woken; and how often it had been as it began its last pass that
    // waited for room or for something to do.
    static std::uint32_t rendererEvent(const Engine& e) {
        return e.impl_->shared_.rendered.rendererEvent_.load();
    }
    static std::uint32_t rendererHeldAt(const Engine& e) {
        return e.impl_->shared_.rendered.rendererHeldAtEvent_.load();
    }
    // It waits for what the live region has yet to let go of in the callback's next cycle.
    static bool rendererWaitsForLive(const Engine& e) {
        return e.impl_->shared_.rendered.rendererOwnerHeld_.load() ==
               static_cast<std::int64_t>(e.impl_->shared_.played.cycles_.load());
    }
    // The next `attempts` prepareRatePlan attempts count as late: each
    // prepares again with the hand later, so S later; three fail, and the
    // recovery seek prepares the plan once more.
    static void lateAttempts(Engine& e, int attempts) {
        e.impl_->control_.lateAttemptsForTests_ = attempts;
    }
    // The newest prepared trajectory change's switch S as a stream frame
    // (INT64_MIN: none, or a seek). Control thread.
    static std::int64_t preparedSwitch(const Engine& e) {
        const detail::Plan* p = e.impl_->control_.ratePreparedTail_;
        if (!p || p->rateSwitchDevice == INT64_MIN) return INT64_MIN;
        return p->rateSwitchDevice - p->rateOrigin;
    }
    // The stream frame where the newest prepared plan takes over (INT64_MIN:
    // none).
    static std::int64_t preparedHand(const Engine& e) {
        const detail::Plan* p = e.impl_->control_.ratePreparedTail_;
        return p ? p->hand.at : INT64_MIN;
    }
    // The song's unwrapped count that an executor played at `stream`: from the
    // newest plan's timeline, which keeps the past it took over. Between manual
    // cycles, soon after that frame.
    static double songCount(const Engine& e, std::int64_t stream) {
        const detail::Plan* const p = e.impl_->control_.ratePreparedTail_;
        const auto device = stream + p->rateOrigin;
        const auto& timeline = *p->timelines[p->timelines[0]->holds(device) ? 0 : 1];
        REQUIRE(timeline.holds(device));
        return timeline.phase(device);
    }
    static void afterEpochTaken(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->shared_.testHooks.epochTaken = {hook, context};
    }
    // Runs `hook` in an executor that found a launch undecided at its frame,
    // before it marks it missed (null: none).
    static void onPendingLaunchMet(Engine& e, void (*hook)(void*), void* context) {
        setLaunchHook(e.impl_->shared_.launch.testHooks.pendingMet, hook, context);
    }
    // … in one whose launch horizon goes to a new epoch, before it says how far
    // it has read there.
    static void onLaunchEpochStored(Engine& e, void (*hook)(void*), void* context) {
        setLaunchHook(e.impl_->shared_.launch.testHooks.epochStored, hook, context);
    }
    template <class Hook>
    static void setLaunchHook(Hook& to, void (*hook)(void*), void* context) {
        to.call.store(nullptr);
        to.context = context;
        to.call.store(hook);
    }
    // Runs `hook` on the renderer before each block, once it knows that it
    // does not hold for a launch. Set while the renderer is held.
    static void beforeRenderedBlock(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->shared_.testHooks.rendererUnheld = {hook, context};
    }
    // Runs `step` on the renderer at each step of its passes, and `taken` in the callback's cycle
    // once it has taken what was handed to it, before it plays. Set before the engine starts.
    using PassStep = Engine::Impl::Shared::TestHooks::PassStep;
    static void whileItMoves(Engine& e, void (*step)(void*, PassStep), void (*taken)(void*),
                             void* context) {
        e.impl_->shared_.testHooks.rendererStep = {step, context};
        e.impl_->shared_.testHooks.plansTaken = {taken, context};
    }
    // Runs `hook` in the callback's cycle right after it has woken the main
    // thread for an edit that waited for a playrate transition (null: none).
    static void afterDeferredWake(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->shared_.testHooks.deferredWoken = {hook, context};
    }
    // The wake for a waiting edit used up, as by a callback preempted before
    // it stored the position it woke for. False: none was asked for.
    static bool takeDeferredWake(Engine& e) {
        return e.impl_->shared_.rate.rateDeferredWake_.exchange(false);
    }
    static void afterCollect(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->control_.afterCollectForTests_ = hook;
        e.impl_->control_.afterCollectContext_ = context;
    }
    // Every instance a kept plan's stages name (pointers only: never used).
    static std::vector<host::Instance*> planInstances(const Engine& e) {
        std::vector<host::Instance*> out;
        for (const auto& plan : e.impl_->control_.plans_)
            for (const auto& node : plan->nodes)
                detail::forEachStage(node, [&](const detail::Stage& st) {
                    if (st.instance) out.push_back(st.instance);
                });
        return out;
    }
    static std::uint64_t beginWrite(Engine& e) {
        const std::uint64_t seq = e.impl_->shared_.xport.xportSeq_.load();
        e.impl_->shared_.xport.xportSeq_.store(seq + 1);
        return seq;
    }
    static void loopAndEpoch(Engine& e, std::int64_t start, std::int64_t end) {
        auto& xport = e.impl_->shared_.xport;
        xport.loop_.ask({start, end, true});
        xport.startLoop_.store({start, end, true}, xport.loop_.request.load());
        xport.epoch_.fetch_add(1);
    }
    // A loop asked for in the epoch that runs, without setLoop's look at how far
    // the executors may be; the latest request, and the renderer's latest look.
    static void askLoop(Engine& e, const LoopRange& loop) {
        e.impl_->publishTransport([&] { e.impl_->shared_.xport.loop_.ask(loop); });
    }
    static std::uint64_t loopAsked(const Engine& e) {
        return e.impl_->shared_.xport.loop_.request.load();
    }
    static std::uint64_t loopSeen(const Engine& e) {
        return e.impl_->shared_.xport.loopSeen_.load(std::memory_order_acquire);
    }
    // ... and one that a renderer at rest took at `stream`, on its way to the
    // callback.
    static void passLoopFrom(Engine& e, const LoopRange& loop, std::int64_t stream) {
        auto& xport = e.impl_->shared_.xport;
        const std::uint64_t request = loopAsked(e) + 1;
        exec(e, Executor::Renderer).loopSeen_ = request;
        exec(e, Executor::Renderer).loop_ = loop;
        askLoop(e, loop);
        REQUIRE(xport.loopMoves_.push({epoch(e), request, stream, loop}));
    }
    // pause()'s and playCountIn()'s writes, held between beginWrite and
    // endWrite as if preempted before they are published.
    static void stopAndEpoch(Engine& e) {
        e.impl_->shared_.count.countFrames_.store(0);
        e.impl_->shared_.count.countSeq_.fetch_add(1);
        e.impl_->shared_.xport.wantPlaying_.store(false);
        e.impl_->shared_.xport.epoch_.fetch_add(1);
    }
    static void countAndPlay(Engine& e, std::int64_t frames, std::int64_t beat, int bar) {
        e.impl_->shared_.count.countFrames_.store(frames);
        e.impl_->shared_.count.countBeat_.store(beat);
        e.impl_->shared_.count.countBar_.store(bar);
        e.impl_->shared_.count.countSeq_.fetch_add(1);
        e.impl_->shared_.xport.wantPlaying_.store(true);
    }
    static void endWrite(Engine& e, std::uint64_t seq) {
        e.impl_->shared_.xport.xportSeq_.store(seq + 2);
    }
    // Read between manual cycles (transport() waits out a held write).
    static bool counting(const Engine& e) { return e.impl_->shared_.count.counting_.load(); }
    static bool callbackPlaying(const Engine& e) {
        return e.impl_->exec_[std::size_t(Executor::Callback)].playing_;
    }
    static std::uint64_t epoch(const Engine& e) { return e.impl_->shared_.xport.epoch_.load(); }
    // Whether the renderer's leave of an epoch still waits for the callback's
    // end (settleLeave).
    static bool leavePending(const Engine& e) {
        return e.impl_->shared_.launch.testHooks.leavePending.load(std::memory_order_acquire);
    }
    // `e`, an entry of the launch log, as it plays in the epoch now: a clip that was launched
    // beside the song's bars is on them again once the song has jumped (launcher.md).
    static LaunchLogEntry playedNow(const Engine& engine, const LaunchLogEntry& e) {
        return engine.impl_->launcher_.playedIn(engine.meterClock().epoch, e);
    }
    // The launch slots a new launch could not take: waiting, or applied and
    // not yet known heard.
    static std::size_t slotsHeld(const Engine& e) {
        const detail::Plan* plan = e.impl_->shared_.handoff.latestPlan_.load();
        std::size_t n = 0;
        for (const detail::LaunchSlot& s : e.impl_->shared_.launch.slots())
            n += !e.impl_->launcher_.spent(s, s.state.load(), plan);
        return n;
    }
    // Whether a launch on track `track` (its id's number) is applied, and
    // the callback has not yet played to its key.
    static bool appliedAhead(const Engine& e, std::uint32_t track) {
        const std::uint64_t current = e.impl_->shared_.xport.epoch_.load();
        const detail::Plan* plan = e.impl_->shared_.handoff.latestPlan_.load();
        for (const detail::LaunchSlot& s : e.impl_->shared_.launch.slots())
            if ((s.state.load() & 7) == detail::LaunchSlot::kApplied && s.track.load() == track &&
                s.epoch.load() == current && detail::slotKey(s, plan) >= e.playedStream(current))
                return true;
        return false;
    }
    // The slots whose switch is still ahead: waiting to apply, or applied in
    // the running epoch at or past what the callback has played.
    static std::size_t slotsAhead(const Engine& e) {
        const std::uint64_t current = e.impl_->shared_.xport.epoch_.load();
        const detail::Plan* plan = e.impl_->shared_.handoff.latestPlan_.load();
        const std::int64_t played = e.playedStream(current);
        std::size_t n = 0;
        for (const detail::LaunchSlot& s : e.impl_->shared_.launch.slots()) {
            const std::uint64_t status = s.state.load() & 7;
            n += status == detail::LaunchSlot::kPending ||
                 status == detail::LaunchSlot::kCommitted ||
                 (status == detail::LaunchSlot::kApplied && s.epoch.load() == current &&
                  detail::slotKey(s, plan) >= played);
        }
        return n;
    }
    // Each held slot: its state word, epoch, verdict, done/required/left
    // bits and key, against the epoch running and what was played there.
    static std::string heldSlots(const Engine& e) {
        const std::uint64_t current = e.impl_->shared_.xport.epoch_.load();
        const detail::Plan* plan = e.impl_->shared_.handoff.latestPlan_.load();
        std::string out = "epoch " + std::to_string(current) + ", played " +
                          std::to_string(e.playedStream(current)) + ":";
        for (const detail::LaunchSlot& s : e.impl_->shared_.launch.slots()) {
            const std::uint64_t st = s.state.load();
            if (e.impl_->launcher_.spent(s, st, plan)) continue;
            out += " [status " + std::to_string(st & 7) + " gen " + std::to_string(st >> 3) +
                   " track " + std::to_string(s.track.load()) + " epoch " +
                   std::to_string(s.epoch.load()) + " verdict " +
                   std::to_string(int(s.verdict.load())) + " done " +
                   std::to_string(int(s.done.load().bits)) + "/" +
                   std::to_string(int(s.required.load().bits)) + " left " +
                   std::to_string(int(s.left.load().bits)) + " key " +
                   std::to_string(s.key.load()) + " target " + std::to_string(s.target.load()) +
                   "]";
        }
        return out;
    }
    // The epoch a late renderer leave went on in (UINT64_MAX: none yet).
    static std::uint64_t launchLateEpoch(const Engine& e) {
        return e.impl_->shared_.launch.lateEpoch_.load();
    }
    // Where in that epoch's stream the renderer settled (INT64_MAX: not yet).
    static std::int64_t launchLateEnd(const Engine& e) {
        return e.impl_->shared_.launch.lateEnd_.load();
    }
    static std::uint64_t rtEpoch(const Engine& e) { return e.impl_->callback_.rtEpoch_; }
    // The epoch of the last frame the callback played, and the frames it
    // played there (read on the callback's thread, as a threaded backend's
    // input hook does, or between manual cycles).
    static std::uint64_t playedEpoch(const Engine& e) {
        return e.impl_->shared_.played.rtPosEpoch_.load();
    }
    static std::int64_t playedFrames(const Engine& e) {
        return e.impl_->shared_.played.rtStream_.load();
    }
    static LoopRange rtLoop(const Engine& e) { return e.impl_->callback_.loopC_; }
    static std::uint64_t rendererEpoch(const Engine& e) {
        return e.impl_->shared_.rendered.epochDone_.load();
    }
    // The epoch the callback finds placed: `epoch` over the one the renderer
    // published, so a newer one stays unplaced for the cycles a manual test
    // runs (it stores the published one back after them). The renderer
    // writes it only as it relocates, which a transport left alone never asks.
    static void placedEpoch(Engine& e, std::uint64_t epoch) {
        e.impl_->shared_.rendered.epochDone_.store(epoch, std::memory_order_release);
    }
    static LoopRange rendererLoop(const Engine& e) {
        return exec(e, Executor::Renderer).loop_;
    }  // after rendererEpoch
    static const detail::Plan& latestPlan(const Engine& e) {
        return *e.impl_->shared_.handoff.latestPlan_.load();
    }
    // The one that the callback plays the live tracks of: behind the latest until it takes that.
    static const detail::Plan& livePlan(const Engine& e) {
        const detail::Plan* live = exec(e, Executor::Live).plan_;
        return live && live->split ? *live : latestPlan(e);
    }
    // How far the renderer is ahead of what the callback played.
    static std::int64_t lead(const Engine& e) {
        return e.impl_->shared_.rendered.renderedStream_.load() -
               e.playedStream(e.impl_->shared_.rendered.epochDone_.load());
    }
    static std::int64_t aheadFrames(const Engine& e) { return e.impl_->start_.aheadFrames_; }
    // The device frame of the clock the executors last published (consumed).
    static std::int64_t consumedDevice(const Engine& e) { return e.impl_->readRateClock().device; }
    // The render-ahead the rings hold (start()), and the device's timing as
    // the main thread takes it (Engine::Impl::takeDevice), in a test's own status.
    static std::int64_t roomFrames(const Engine& e) { return e.impl_->start_.roomFrames_; }
    static void takeDevice(Engine& e, const BackendStatus& device) { e.impl_->takeDevice(device); }
    // The latencies the callback hands sync and LTC: {output, input}.
    static std::pair<std::int64_t, std::int64_t> syncLatencies(const Engine& e) {
        return {e.impl_->shared_.sync.syncOutputLatency_.load(),
                e.impl_->shared_.sync.syncInputLatency_.load()};
    }
    // What the callback has played of the current epoch (manual backends:
    // between cycles, on the test's thread).
    static std::int64_t played(const Engine& e) {
        return e.playedStream(e.impl_->shared_.xport.epoch_.load());
    }
    // The renderer waits for the callback to free room (a ring or its lead).
    static bool rendererWaitsForRoom(const Engine& e) {
        return e.impl_->shared_.rendered.rendererWakeAt_.load() != INT64_MAX;
    }
    // The renderer waits for the disk.
    static bool rendererWaitsForDisk(const Engine& e) {
        return e.impl_->shared_.rendered.rendererDiskHeld_.load();
    }
    static std::size_t pooledRings(const Engine& e) { return e.impl_->control_.ringPool_.size(); }
    static std::uint64_t callbackGeneration(const Engine& e) {
        return e.impl_->shared_.handoff.callbackGen_.load();
    }
    // Whether the plan the callback plays is still held (manual backends).
    static bool livePlanKept(const Engine& e) {
        const detail::Plan* live = exec(e, Executor::Live).plan_;
        return !live ||
               std::any_of(e.impl_->control_.plans_.begin(), e.impl_->control_.plans_.end(),
                           [&](const auto& p) { return p.get() == live; });
    }
    // Whether every plan an executor may still be using (from the oldest
    // generation either has acknowledged) keeps all its rings.
    static bool ringsInUseKept(const Engine& e) {
        const std::uint64_t oldest = std::min(e.impl_->shared_.handoff.stoppedGen_.load(),
                                              e.impl_->shared_.handoff.callbackGen_.load());
        for (const auto& p : e.impl_->control_.plans_)
            if (p->generation >= oldest)
                for (const auto* rings : {&p->frontierRings, &p->recordRings})
                    for (const auto& ring : *rings)
                        if (!ring) return false;
        return true;
    }
    // The frontier rings of the plan the callback plays (manual backends run
    // the callback on the test's thread).
    static std::vector<const detail::ChunkRing*> liveRings(const Engine& e) {
        std::vector<const detail::ChunkRing*> out;
        if (const detail::Plan* live = exec(e, Executor::Live).plan_)
            for (const auto& ring : live->frontierRings) out.push_back(ring.get());
        return out;
    }
    static std::vector<const detail::ChunkRing*> planRings(const Engine& e) {
        std::vector<const detail::ChunkRing*> out;
        for (const auto& plan : e.impl_->control_.plans_) {
            for (const auto& ring : plan->frontierRings) out.push_back(ring.get());
            for (const auto& ring : plan->recordRings) out.push_back(ring.get());
        }
        return out;
    }
    static auto deadline(std::chrono::steady_clock::time_point now,
                         std::chrono::steady_clock::time_point next, bool idleWork,
                         std::chrono::steady_clock::duration safety = std::chrono::seconds(1)) {
        return Engine::Impl::rendererDeadline(now, next, idleWork, safety);
    }
    static auto stoppedDeadline(std::chrono::steady_clock::time_point next,
                                std::chrono::steady_clock::time_point last, bool requested) {
        return Engine::Impl::stoppedRenderDeadline(next, last, requested);
    }
    static auto safety(const Engine& e) { return e.impl_->rendererSafetyTimeout(); }
    static void playing(Engine& e, bool playing) {  // the renderer's
        exec(e, Executor::Renderer).playing_ = playing;
    }
    static void rendererState(Engine& e, detail::Plan& plan, std::int64_t stream,
                              std::int64_t ahead) {
        Engine::Impl::ExecutorState& rx = exec(e, Executor::Renderer);
        rx.plan_ = &plan;
        rx.playing_ = true;
        rx.stream_ = stream;
        e.impl_->start_.aheadFrames_ = ahead;
        e.impl_->shared_.rendered.primeAhead_.store(ahead);  // what the renderer reads
        e.impl_->start_.ring_ = std::make_unique<detail::ChunkRing>(4, 64);
    }
    static detail::ChunkRing& ring(Engine& e) { return *e.impl_->start_.ring_; }
    static std::int64_t target(const Engine& e, std::uint64_t epoch = 0) {
        return e.impl_->rendererSpaceTarget(epoch);
    }
    static bool room(const Engine& e, std::uint64_t epoch = 0) {
        return e.impl_->rendererHasRoom(epoch);
    }
    static void arm(Engine& e, std::int64_t target) {
        e.impl_->shared_.rendered.rendererHeldAtEvent_.store(
            e.impl_->shared_.rendered.rendererEvent_.load());
        e.impl_->shared_.rendered.rendererWakeAt_.store(target);
    }
    static void raisePeriodDuringPlayback(Engine& e, std::uint32_t period) {
        e.impl_->shared_.xport.wantPlaying_.store(true);
        e.impl_->shared_.played.reportedPlaying_.store(true);
        e.impl_->shared_.rendered.renderedStream_.store(exec(e, Executor::Renderer).stream_);
        e.impl_->start_.roomFrames_ = 2 * period;
        e.impl_->setHorizon(period);
    }
    static void consume(Engine& e, std::int64_t stream) SUPPLE_RT {
        e.impl_->shared_.played.rtStream_.store(stream);
        e.impl_->shared_.played.rtPosEpoch_.store(0);
        e.impl_->wakeRendererConsumed();
    }
    static auto event(const Engine& e) { return e.impl_->shared_.rendered.rendererEvent_.load(); }
    static detail::Recorder& recorder(Engine& e) { return *e.impl_->control_.recorderOwned_; }
    // The latest plan's handover (a playrate plan's, prepared on the main
    // thread) and the returns to the arrangement the engine recorded.
    static std::int64_t latestHandAt(const Engine& e) {
        return e.impl_->shared_.handoff.latestPlan_.load()->hand.at;
    }
    // An ack drained late, as the callback's can be behind the renderer's
    // (only between manual blocks: the callback is the ring's producer).
    static void drainedLate(Engine& e, const LaunchLogEntry& x) {
        detail::LaunchAck a;
        a.track = x.track.n;
        a.clip = x.clip.n;
        a.epoch = x.epoch;
        a.action = static_cast<std::uint8_t>(x.action);
        a.stream = x.runningFrame;
        a.anchorSample = x.anchorSample;
        a.songFrame = x.songFrame;
        a.anchorBeat = x.anchorBeat;
        (void)e.impl_->shared_.launch.acks_[Side::Callback]->push(a);
    }
    static std::uint64_t returnAcksDropped(const Engine& e) {
        return e.impl_->shared_.launch.faults.returnsDropped.load();
    }
    static std::uint64_t returnAcksDuplicated(const Engine& e) {
        return e.impl_->launcher_.returnsDuplicated();
    }
    static std::uint64_t launchAcksDropped(const Engine& e) {
        return e.impl_->shared_.launch.faults.acksDropped.load();
    }
    // The renderer's launch acks dropped as by a full ring.
    static void dropRendererAcks(Engine& e, bool on) {
        e.impl_->shared_.launch.testHooks.dropRendererAcks.store(on);
    }
    // Released, the renderer is woken: a hold on the leave is looked at again
    // at once, not at its safety timeout.
    static void rendererLeaveLate(Engine& e, bool on) {
        e.impl_->shared_.launch.testHooks.rendererLeavesLate.store(on);
        if (!on) {
            e.impl_->shared_.rendered.rendererLaunchHeld_.store(false);
            e.impl_->wakeRenderer();
        }
    }
    // The renderer's relocate() waits for the callback to enter an epoch
    // without their timeout, and awaitRendered() stops polling a relocating
    // renderer awake, so a missed wake hangs a threaded test (and its ctest
    // timeout reports it) instead of costing a timeout. The renderer's quit
    // still ends the waits: stop() never hangs on this.
    static void patientRelocate(Engine& e, bool on) {
        e.impl_->shared_.testHooks.patientRelocateForTests_.store(on);
    }
    static bool rendererLaunchHeld(const Engine& e) {
        return e.impl_->shared_.rendered.rendererLaunchHeld_.load();
    }
    // Holding for a launch placed again, and such holds given up.
    static bool rendererAgainHeld(const Engine& e) {
        return e.impl_->shared_.rendered.rendererAgainHeld_.load();
    }
    static std::uint64_t launchAgainOutlasted(const Engine& e) {
        return e.impl_->shared_.launch.faults.againOutlasted.load();
    }
    // By cause: given up, passed, no frame (LaunchControl::Later).
    static std::array<std::uint64_t, 3> launchPlacedLater(const Engine& e) {
        return e.impl_->launcher_.placedLater();
    }
    // What the listener has played of the current epoch.
    static std::int64_t playedStream(const Engine& e) {
        return e.playedStream(e.impl_->shared_.xport.epoch_.load());
    }
    // Launches placed at a play start that were missed all the same, on every
    // path. Launches of the renderer's epoch passed while its leave was
    // pending, on every path.
    static std::uint64_t passedPending(const Engine& e) {
        return e.impl_->shared_.launch.faults.passedPending.load();
    }
    static std::uint64_t playStartMissed(const Engine& e) {
        std::uint64_t n = 0;
        for (const auto& c : e.impl_->shared_.launch.faults.playStartMissed) n += c.load();
        return n;
    }
    // A track's channel's shift in the latest plan (its launches' switch
    // frame is their target plus it).
    static std::int64_t launchShift(const Engine& e, model::Id track) {
        return detail::launchShift(e.impl_->shared_.handoff.latestPlan_.load(), track);
    }
    // The in-callback executor's ack ring made full with filler, as if it
    // were tiny (the test thread runs the Manual backend's cycles, so
    // nothing pushes meanwhile); emptyLaunchRing discards what it holds,
    // before the main thread drains it.
    static std::size_t fillLaunchRing(Engine& e) {
        std::size_t n = 0;
        while (e.impl_->shared_.launch.acks_[Side::Callback]->push(detail::LaunchAck{})) ++n;
        return n;
    }
    static std::size_t emptyLaunchRing(Engine& e) {
        std::size_t n = 0;
        detail::LaunchAck a;
        while (e.impl_->shared_.launch.acks_[Side::Callback]->pop(a)) ++n;
        return n;
    }
    // The returns the log holds (an executor's ack, or the fallback for a
    // lost one), in its order.
    static std::vector<LaunchLogEntry> launchReturns(const Engine& e) {
        std::vector<LaunchLogEntry> out;
        const detail::LaunchLog& log = e.impl_->launcher_.log();
        for (std::size_t i = 0; i < log.size(); ++i)
            if (log.meta(i).isReturn) out.push_back(log[i]);
        return out;
    }
    // A full ring, as the in-callback executor would have met it: its
    // return acks waiting are lost and counted (the test thread runs the
    // Manual backend's cycles, so nothing pushes meanwhile).
    static std::size_t loseReturnAcks(Engine& e) {
        std::vector<detail::LaunchAck> keep;
        std::size_t lost = 0;
        detail::LaunchAck a;
        while (e.impl_->shared_.launch.acks_[Side::Callback]->pop(a)) {
            if (a.returned)
                ++lost;
            else
                keep.push_back(a);
        }
        for (const auto& k : keep) (void)e.impl_->shared_.launch.acks_[Side::Callback]->push(k);
        e.impl_->shared_.launch.faults.returnsDropped.fetch_add(lost);
        return lost;
    }
    static void enqueueOutput(Engine& e, model::Id fx, std::uint32_t param,
                              host::OutputEvent::Kind kind, double value = 0) {
        PluginOutput p;
        p.fx = fx;
        p.planGeneration = e.planGeneration();
        p.epoch = e.meterClock().epoch;
        p.idle = true;
        p.event.kind = kind;
        p.event.paramId = param;
        p.event.value = value;
        REQUIRE(e.impl_->pluginOutputs_.rings_[Side::Callback]->push(p));
    }
    // The two halves of a counted, named drop, to order them as a preempted
    // callback could.
    static void countOutputDrop(Engine& e) {
        e.impl_->pluginOutputs_.dropped_.fetch_add(1, std::memory_order_relaxed);
    }
    static void nameOutputDrop(Engine& e, model::Id fx) { e.impl_->pluginOutputs_.nameDropped(fx); }
};
}  // namespace supple::engine
