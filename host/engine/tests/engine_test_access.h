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

#include <supple/base/rt.h>
#include <supple/engine/realtime.h>

#include "engine_impl.h"
#include "live_workers.h"
#include "plan.h"
#include "recording.h"

namespace supple::engine {
// A main-thread transport write stalled halfway (preempted after the odd
// sequence store), and the executors' view of the epoch.
struct EngineTestAccess {
    // An executor's own state (ADR-0107), without the debug owner-thread
    // check: the tests read it between manual cycles, before start(), or
    // once the executor has handed it over.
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
        e.impl_->wakeOutputConsumed();
    }
    static std::uint64_t outputSeen(const Engine& e) { return e.impl_->callback_.outputWakeSeen_; }
    static std::uint64_t outputSerial(const Engine& e) {
        return e.impl_->shared_.outputs.outputWakeSerial_.load();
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
    static std::uint32_t launchesQueued(const Engine& e) {
        return e.impl_->shared_.launch.launchesQueued_.load();
    }
    static void beforeLaunchCommit(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->control_.launchCommitForTests_ = hook;
        e.impl_->control_.launchCommitContext_ = context;
    }
    // Runs `hook` in publishLaunch with each slot written and not yet
    // pending (null: none).
    static void whileLaunchWritten(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->control_.launchWrittenForTests_ = hook;
        e.impl_->control_.launchWrittenContext_ = context;
    }
    static void wakeRenderer(Engine& e) { e.impl_->wakeRenderer(); }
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
    static void afterEpochTaken(Engine& e, void (*hook)(void*), void* context) {
        e.impl_->shared_.testHooks.epochTakenForTests_ = hook;
        e.impl_->shared_.testHooks.epochTakenContext_ = context;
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
        e.impl_->shared_.xport.loopStart_.store(start);
        e.impl_->shared_.xport.loopEnd_.store(end);
        e.impl_->shared_.xport.loopOn_.store(true);
        e.impl_->shared_.xport.epoch_.fetch_add(1);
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
    // end (settleLeave; round 201 F2).
    static bool leavePending(const Engine& e) {
        return e.impl_->shared_.testHooks.rendererLeavePendingForTests_.load(
            std::memory_order_acquire);
    }
    // The launch slots a new launch could not take (round 205): waiting, or
    // applied and not yet known heard.
    static std::size_t slotsHeld(const Engine& e) {
        const std::uint64_t current = e.impl_->shared_.xport.epoch_.load();
        const detail::Plan* plan = e.impl_->shared_.handoff.latestPlan_.load();
        std::size_t n = 0;
        for (const Engine::Impl::LaunchSlot& s : *e.impl_->shared_.launch.launchSlots_)
            n += !e.impl_->slotReusable(s, s.state.load(), current, plan);
        return n;
    }
    // Whether a launch on track `track` (its id's number) is applied, and
    // the callback has not yet played to its key.
    static bool appliedAhead(const Engine& e, std::uint32_t track) {
        const std::uint64_t current = e.impl_->shared_.xport.epoch_.load();
        const detail::Plan* plan = e.impl_->shared_.handoff.latestPlan_.load();
        for (const Engine::Impl::LaunchSlot& s : *e.impl_->shared_.launch.launchSlots_)
            if ((s.state.load() & 7) == Engine::Impl::LaunchSlot::kApplied &&
                s.track.load() == track && s.epoch.load() == current &&
                e.impl_->slotKey(s, plan) >= e.playedStream(current))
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
        for (const Engine::Impl::LaunchSlot& s : *e.impl_->shared_.launch.launchSlots_) {
            const std::uint64_t status = s.state.load() & 7;
            n += status == Engine::Impl::LaunchSlot::kPending ||
                 status == Engine::Impl::LaunchSlot::kCommitted ||
                 (status == Engine::Impl::LaunchSlot::kApplied && s.epoch.load() == current &&
                  e.impl_->slotKey(s, plan) >= played);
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
        for (const Engine::Impl::LaunchSlot& s : *e.impl_->shared_.launch.launchSlots_) {
            const std::uint64_t st = s.state.load();
            if (e.impl_->slotReusable(s, st, current, plan)) continue;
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
        return e.impl_->shared_.launch.launchLateEpoch_.load();
    }
    // Where in that epoch's stream the renderer settled (INT64_MAX: not yet).
    static std::int64_t launchLateEnd(const Engine& e) {
        return e.impl_->shared_.launch.launchLateEnd_.load();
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
    // The handoff the callback last skipped (round 180 F2), and one set as
    // a skip leaves it: the latest plan by default (between manual cycles).
    static const detail::Plan* classBase(const Engine& e) { return e.impl_->callback_.classBase_; }
    static void skipped(Engine& e, detail::Plan* plan = nullptr) {
        e.impl_->callback_.classBase_ = plan ? plan : e.impl_->shared_.handoff.latestPlan_.load();
    }
    // The renderer waits for the callback to free room (a ring or its lead).
    static bool rendererWaitsForRoom(const Engine& e) {
        return e.impl_->shared_.rendered.rendererWakeAt_.load() != INT64_MAX;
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
        return e.impl_->shared_.handoff.latestPlan_.load()->handAt;
    }
    // An ack drained late, as the callback's can be behind the renderer's
    // (only between manual blocks: the callback is the ring's producer).
    static void drainedLate(Engine& e, const LaunchLogEntry& x) {
        Engine::Impl::LaunchAck a;
        a.track = x.track.n;
        a.clip = x.clip.n;
        a.epoch = x.epoch;
        a.action = static_cast<std::uint8_t>(x.action);
        a.stream = x.runningFrame;
        a.anchorSample = x.anchorSample;
        a.songFrame = x.songFrame;
        a.anchorBeat = x.anchorBeat;
        (void)e.impl_->shared_.launch.callbackLaunchAcks_->push(a);
    }
    static std::uint64_t returnAcksDropped(const Engine& e) {
        return e.impl_->shared_.launch.returnAcksDropped_.load();
    }
    static std::uint64_t returnAcksDuplicated(const Engine& e) {
        return e.impl_->control_.returnAcksDuplicated_;
    }
    static std::uint64_t launchAcksDropped(const Engine& e) {
        return e.impl_->shared_.launch.launchAcksDropped_.load();
    }
    // The renderer's launch acks dropped as by a full ring (ADR-0097, dated
    // 2026-11-26: judged once their switch is known to be heard).
    static void dropRendererAcks(Engine& e, bool on) {
        e.impl_->shared_.testHooks.dropRendererAcksForTests_.store(on);
    }
    // Released, the renderer is woken: a hold on the leave (round 209) is
    // looked at again at once, not at its safety timeout.
    static void rendererLeaveLate(Engine& e, bool on) {
        e.impl_->shared_.testHooks.rendererLeaveLateForTests_.store(on);
        if (!on) {
            e.impl_->shared_.rendered.rendererLaunchHeld_.store(false);
            e.impl_->wakeRenderer();
        }
    }
    // ADR-0107 F3: the renderer's relocate() waits for the callback to enter
    // an epoch without their timeout, and awaitRendered() stops polling a
    // relocating renderer awake, so a missed wake hangs a threaded test (and
    // its ctest timeout reports it) instead of costing a timeout. The
    // renderer's quit still ends the waits: stop() never hangs on this.
    static void patientRelocate(Engine& e, bool on) {
        e.impl_->shared_.testHooks.patientRelocateForTests_.store(on);
    }
    static bool rendererLaunchHeld(const Engine& e) {
        return e.impl_->shared_.rendered.rendererLaunchHeld_.load();
    }
    // Round 227: holding for a launch placed again, and such holds given up.
    static bool rendererAgainHeld(const Engine& e) {
        return e.impl_->shared_.rendered.rendererAgainHeld_.load();
    }
    static std::uint64_t launchAgainOutlasted(const Engine& e) {
        return e.impl_->shared_.launch.launchAgainOutlasted_.load();
    }
    // By cause: given up, passed, no frame (Engine::Impl::kLater*).
    static std::array<std::uint64_t, 3> launchPlacedLater(const Engine& e) {
        return e.impl_->control_.launchPlacedLater_;
    }
    // What the listener has played of the current epoch.
    static std::int64_t playedStream(const Engine& e) {
        return e.playedStream(e.impl_->shared_.xport.epoch_.load());
    }
    // Launches placed at a play start that were missed all the same, on
    // every path (round 209, round 211 F1).
    // Launches of the renderer's epoch passed while its leave was pending,
    // on every path (round 214).
    static std::uint64_t passedPending(const Engine& e) {
        std::uint64_t n = 0;
        for (const auto& c : e.impl_->shared_.launch.launchPassedPending_) n += c.load();
        return n;
    }
    static std::uint64_t playStartMissed(const Engine& e) {
        std::uint64_t n = 0;
        for (const auto& c : e.impl_->shared_.launch.launchPlayStartMissed_) n += c.load();
        return n;
    }
    // A track's channel's shift in the latest plan (its launches' switch
    // frame is their target plus it).
    static std::int64_t launchShift(const Engine& e, model::Id track) {
        return Engine::Impl::launchShift(e.impl_->shared_.handoff.latestPlan_.load(), track);
    }
    // The in-callback executor's ack ring made full with filler, as if it
    // were tiny (the test thread runs the Manual backend's cycles, so
    // nothing pushes meanwhile); emptyLaunchRing discards what it holds,
    // before the main thread drains it.
    static std::size_t fillLaunchRing(Engine& e) {
        std::size_t n = 0;
        while (e.impl_->shared_.launch.callbackLaunchAcks_->push(Engine::Impl::LaunchAck{})) ++n;
        return n;
    }
    static std::size_t emptyLaunchRing(Engine& e) {
        std::size_t n = 0;
        Engine::Impl::LaunchAck a;
        while (e.impl_->shared_.launch.callbackLaunchAcks_->pop(a)) ++n;
        return n;
    }
    // The returns the log holds (an executor's ack, or the fallback for a
    // lost one), in its order.
    static std::vector<LaunchLogEntry> launchReturns(const Engine& e) {
        std::vector<LaunchLogEntry> out;
        for (std::size_t i = 0; i < e.impl_->control_.launchLog_.size(); ++i)
            if (e.impl_->control_.launchMeta_[i].isReturn)
                out.push_back(e.impl_->control_.launchLog_[i]);
        return out;
    }
    // A full ring, as the in-callback executor would have met it: its
    // return acks waiting are lost and counted (the test thread runs the
    // Manual backend's cycles, so nothing pushes meanwhile).
    static std::size_t loseReturnAcks(Engine& e) {
        std::vector<Engine::Impl::LaunchAck> keep;
        std::size_t lost = 0;
        Engine::Impl::LaunchAck a;
        while (e.impl_->shared_.launch.callbackLaunchAcks_->pop(a)) {
            if (a.returned)
                ++lost;
            else
                keep.push_back(a);
        }
        for (const auto& k : keep) (void)e.impl_->shared_.launch.callbackLaunchAcks_->push(k);
        e.impl_->shared_.launch.returnAcksDropped_.fetch_add(lost);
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
        REQUIRE(e.impl_->shared_.outputs.callbackOutputs_->push(p));
    }
    // The two halves of a counted, named drop, to order them as a preempted
    // callback could.
    static void countOutputDrop(Engine& e) {
        e.impl_->shared_.outputs.outputDrops_.fetch_add(1, std::memory_order_relaxed);
    }
    static void nameOutputDrop(Engine& e, model::Id fx) { e.impl_->noteDroppedFx(fx); }
};
}  // namespace supple::engine
