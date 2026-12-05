// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine's renderer thread (ADR-0012, supple/engine/realtime.h): epoch
// relocation, its wakes and deadlines, plan adoption and its loop.
#include "realtime_internal.h"
#include "supple/engine/bench_probe.h"
#include "supple/engine/realtime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>

#include "plan.h"
#include "rack_runtime.h"
#include "supple/base/rt.h"

namespace supple::engine {

std::uint64_t Engine::relocate(std::uint64_t previous) {
    ExecutorState& rx = exec(Executor::Renderer);
    // The newest epoch with its own seek and loop (never a loop or seek of a
    // later epoch paired with this one). Bounded like the callback's read: the
    // renderer is its plugins' audio thread, so it never waits for the main
    // thread to finish a write. A write in progress leaves this pass without
    // relocating (the epoch still differs from `seen`, so the loop tries again
    // after publication wakes it).
    TransportSnapshot t;
    if (!readTransport(t, kRendererTransportTries)) return previous;
    const std::uint64_t epoch = t.epoch;
    // Waits, bounded by `safety`, for the callback to enter `epoch` (it wakes
    // the renderer as it does) or for the renderer's quit. Under the tests'
    // patient switch the wait ends only at those wakes, so a missed wake
    // hangs a threaded test instead of costing a timeout (ADR-0107 F3).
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
    // What it applied ahead of the listener in `previous` (ADR-0097, dated
    // 2026-11-26): the frames heard there are final once the callback has
    // entered the new epoch, so it waits for that here on a seek as well
    // (bounded, as for a pause below); a manual backend's callback runs only
    // when its caller says, so its count is final already. Only its own
    // nodes: on a split plan the live ones are the callback's, which writes
    // their records as it adopts a plan (carryLaunchUndos), and the renderer
    // takes back only its own (takeBackNodes, class 0).
    const bool undos =
        rx.plan_ &&
        std::any_of(rx.plan_->nodes.begin(), rx.plan_->nodes.end(), [&](const detail::Node& n) {
            return (!rx.plan_->split || !n.live) && n.launchUndoCount > 0;
        });
    if (t.seekSeq != rx.seekSeen_) {
        rx.seekSeen_ = t.seekSeq;
        rx.pos_ = t.seekSample;
        if (undos && start_.midiSource_->ownsThread() &&
            !shared_.testHooks.rendererLeaveLateForTests_.load(std::memory_order_relaxed))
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
            awaitEntered(shared_.xport.wantPlaying_.load(std::memory_order_acquire)
                             ? rendererSafetyTimeout()
                             : std::chrono::seconds(1));
        rx.pos_ = playedPosition(previous, rx.epochStart_);
    }
    // Where hearing ended in the epoch left: the callback's end once it has
    // left it; with a manual backend, whose callback runs only when told,
    // what it consumed is final already. Unknown (the wait timed out, or the
    // test hook): settled once the callback's end is known, nothing applied
    // or taken back until then (settleLeave; round 201 F2).
    std::optional<std::int64_t> leftEnd;
    if (shared_.testHooks.rendererLeaveLateForTests_.load(std::memory_order_relaxed))
        leftEnd = std::nullopt;
    else if (!start_.midiSource_->ownsThread())
        leftEnd = playedStream(previous);
    else
        leftEnd = heardEnd(previous);
    if (render().launchLeavePending_ != UINT64_MAX) {
        // Still waiting for an earlier leave's verdicts: it applied nothing
        // since, so its records are that epoch's (settled first). It left
        // this one too, having applied nothing there (round 205 F3); the
        // late span moves on to the epoch it goes on in, once it renders
        // there before the leave settles (launchesAt; round 209).
        markLeft(kRendererBit, previous, epoch);
        render().launchLeaveUndos_ = true;  // marked as before, whatever it left behind
    } else if (leftEnd) {
        shared_.launch.launchLeftEpoch_[Side::Renderer] = previous;
        shared_.launch.launchLeftEnd_[Side::Renderer] = *leftEnd;
        leaveLaunchEpoch(kRendererBit, rx.plan_, previous, *leftEnd);
        if (rx.plan_) takeBackNodes(*rx.plan_, NodeClass::Rendered, previous, *leftEnd);
        markLeft(kRendererBit, previous, epoch);
    } else {
        render().launchLeavePending_ = previous;
        // What it renders before the leave settles may still hold a switch
        // that was not heard: a capture over those frames is not as heard
        // (marked as it renders them, launchesAt: a leave that settles first,
        // as at a play start the renderer holds for, renders none; round 209).
        render().launchLeaveUndos_ = undos;
    }
    if (rx.plan_) {
        detail::locateClass(*rx.plan_, rx.pos_, false);
        resetOwned(rx.processing_, rx.plan_);
    }
    shared_.rendered.rendererLaunchHeld_.store(false,
                                               std::memory_order_release);  // re-decided from here
    rx.epochStart_ = rx.pos_;
    shared_.rendered.epochStart_.store(rx.pos_);
    rx.stream_ = 0;
    shared_.rendered.renderedStream_.store(0, std::memory_order_release);
    rx.loop_ = t.loop;
    shared_.rendered.epochDone_.store(epoch, std::memory_order_release);
    return epoch;
}

void Engine::wakeRenderer() SUPPLE_RT {
    if (!start_.options_.anticipative) return;
    shared_.rendered.rendererEvent_.fetch_add(1, std::memory_order_release);
    rt::wake(shared_.rendered.rendererEvent_);
}

void Engine::wakeRendererConsumed() SUPPLE_RT {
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

std::chrono::steady_clock::time_point Engine::rendererDeadline(
    std::chrono::steady_clock::time_point now, std::chrono::steady_clock::time_point idleNext,
    bool idleWork, std::chrono::steady_clock::duration safetyTimeout) {
    const auto safety = now + safetyTimeout;
    return idleWork ? std::min(idleNext, safety) : safety;
}

std::chrono::steady_clock::time_point Engine::stoppedRenderDeadline(
    std::chrono::steady_clock::time_point next, std::chrono::steady_clock::time_point last,
    bool requested) {
    return requested ? std::min(next, last + std::chrono::milliseconds(1)) : next;
}

std::chrono::steady_clock::duration Engine::rendererSafetyTimeout() const {
    const ExecutorState& rx = exec(Executor::Renderer);
    if (rx.playing_ && rx.plan_ && !shared_.rendered.hold_.load(std::memory_order_acquire) &&
        (!rx.plan_->split || rx.plan_->feedsCallback()))
        return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(0.5 * static_cast<double>(start_.aheadFrames_) /
                                          start_.config_.sampleRate));
    return std::chrono::seconds(1);
}

std::int64_t Engine::rendererSpaceTarget(std::uint64_t epoch) const {
    const ExecutorState& rx = exec(Executor::Renderer);
    if (!rx.playing_ || !rx.plan_ || shared_.rendered.hold_.load(std::memory_order_acquire) ||
        rx.stream_ >= shared_.rendered.holdFrom_.load(std::memory_order_acquire) ||
        (rx.plan_->split && !rx.plan_->feedsCallback()))
        return INT64_MAX;
    // The horizon allows another whole render block once ahead < aheadFrames_.
    auto target = rx.stream_ - start_.aheadFrames_ + 1;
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
    for (const auto& ring : rx.plan_->recordRings) requireSlot(*ring);  // ADR-0057
    return target;
}

bool Engine::rendererHasRoom(std::uint64_t epoch) const {
    const ExecutorState& rx = exec(Executor::Renderer);
    // Read consumption first, including after arming a callback wake.
    const auto played = playedStream(epoch);
    if (!rx.playing_ || !rx.plan_ || shared_.rendered.hold_.load(std::memory_order_acquire) ||
        rx.stream_ >= shared_.rendered.holdFrom_.load(std::memory_order_acquire) ||
        rx.stream_ - played >= start_.aheadFrames_)
        return false;
    for (const auto& ring : rx.plan_->recordRings)  // recorded masters (ADR-0057)
        if (!ring->slot()) return false;
    if (rx.plan_->split) {
        if (!rx.plan_->feedsCallback()) return false;
        for (const auto& ring : rx.plan_->frontierRings)
            if (!ring->slot()) return false;
        return true;
    }
    return (rx.plan_->rateOutput ? rx.plan_->rateOutput->slot() : start_.ring_->slot()) != nullptr;
}

// Both halves of adoption follow the callback's RT rules. Transport relocation
// between them may wait for the callback's epoch acknowledgement; source/graph
// preparation never belongs to either half.
void Engine::adoptRendererSources(detail::Plan* next) SUPPLE_RT {
    ExecutorState& rx = exec(Executor::Renderer);
    // Continuable only while playing, from a plan of the same kind: two unity
    // plans, or two rate plans adopted at their prepared boundary without a
    // seek (rateAdoption is Ready only at stream == handAt, where
    // rateHandDevice is this renderer's own device position, so rx.pos_ below
    // stays put). Between unity and rate the device coordinate changes.
    const bool sameKind = rx.plan_ && next && rx.plan_->rateEnabled == next->rateEnabled;
    const bool continuable =
        sameKind && rx.playing_ &&
        (!next->rateEnabled || (next->rateSeekSequence == 0 && rx.stream_ == next->handAt &&
                                rx.pos_ == next->rateHandDevice));
    if (rx.plan_ && next) {
        detail::carryRateSources(*rx.plan_, *next, NodeClass::Rendered);
        detail::carryMix(*rx.plan_, *next, NodeClass::Rendered);
        // A node moving into the live region: the callback may continue it
        // from the handoff, where this renderer stopped, with its voices,
        // delay lines, console state and plug-in state (not reset). Its share
        // of `next` is untouched until the handoff is published below.
        if (continuable) detail::carryMix(*rx.plan_, *next, NodeClass::Live, NodeClass::Rendered);
    }
    if (next) next->handContinuable = next->liveCarried = continuable;
    detail::adoptRackModules(rx.plan_ ? &rx.plan_->rendererModules : nullptr,
                             next ? &next->rendererModules : nullptr, &rx.processing_);
    adoptShare(rx.processing_, next ? &next->rendererInstances : nullptr, &rx.processing_,
               continuable ? &next->liveInstances : nullptr);
    rx.plan_ = next;
    if (next && next->rateEnabled) rx.pos_ = next->rateHandDevice;
}

void Engine::publishRendererPlan(detail::Plan& next, std::uint64_t epoch,
                                 bool queuedRate) SUPPLE_RT {
    ExecutorState& rx = exec(Executor::Renderer);
    detail::locateClass(next, rx.pos_, false, false);
    if (next.rateEnabled) {
        if (!rx.playing_) rx.stream_ = next.handAt;
    } else {
        next.handAt = rx.stream_;  // unity handoff, renderer -> callback only
        next.handEpoch = epoch;
    }
    if (queuedRate) shared_.handoff.ratePlanRequests_.consume();
    // Its returns, before the callback can see the plan (the live nodes
    // carried from this renderer's included).
    ackReturns(next, NodeClass::All, Side::Renderer, epoch, rx.stream_);
    // Queued for the callback before the adoption is reported, so a caller
    // of awaitPlan() knows the callback's next cycle takes it.
    shared_.handoff.planHandoffs_.push(&next);  // space checked before adoption
    shared_.handoff.stoppedGen_.store(next.generation, std::memory_order_release);
    shared_.handoff.handPlan_.store(&next, std::memory_order_release);
    notifyMain();
}

void Engine::rendererLoop(std::uint64_t seen) {
    ExecutorState& rx = exec(Executor::Renderer);
    const std::uint32_t block = start_.options_.renderBlock;
    const auto blockTime = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(static_cast<double>(block) / start_.config_.sampleRate));
    auto idleNext = std::chrono::steady_clock::now();  // the next stopped block
    auto idleLast = idleNext - std::chrono::milliseconds(1);
    const void* self = &rx.processing_;
    for (;;) {
        // Observe the notification before every predicate. A publication during
        // this pass changes the word, so FUTEX_WAIT cannot miss its wake.
        const auto event = shared_.rendered.rendererEvent_.load(std::memory_order_acquire);
        if (shared_.shutdown.rendererQuit_.load(std::memory_order_acquire)) break;
        shared_.rendered.rendererWakeAt_.store(INT64_MAX);
        // Held only while its leave is pending and it waits below: a wake
        // (awaitRendered's) leaves it held until it renders or relocates,
        // and a settled leave (a stop, a relocation) ends it (round 211).
        if (render().launchLeavePending_ == UINT64_MAX)
            shared_.rendered.rendererLaunchHeld_.store(false, std::memory_order_release);
        shared_.rendered.rendererAgainHeld_.store(false, std::memory_order_release);
        if (rx.playing_ && rx.plan_ && rx.plan_->split && !rx.plan_->feedsCallback()) {
            // Everything is live: nothing to render. Stay one render-ahead
            // span past what the callback played, so that a plan giving the
            // renderer work takes over where it can still render ahead (the
            // usual edit horizon), not back at the epoch's start. Advanced
            // like rendering would (stream and timeline together, through the
            // loop), before the adoption below: the callback may have run far
            // since the last pass.
            std::int64_t target = (playedStream(seen) + start_.aheadFrames_ + 63) / 64 * 64;
            detail::Plan* pending = nullptr;
            if (shared_.handoff.ratePlanRequests_.peek(pending) && pending->handEpoch == seen &&
                pending->rateSeekSequence == 0 && pending->handAt >= rx.stream_)
                target = std::min(target, pending->handAt);
            for (std::int64_t left = target - rx.stream_; left > 0;) {
                auto k = detail::rateUntil(
                    *rx.plan_, rx.pos_,
                    static_cast<std::uint32_t>(std::min<std::int64_t>(left, rx.plan_->block)),
                    rx.loop_, NodeClass::Rendered);
                // The launch queue still hears from this executor: its
                // horizon, and that it has nothing of an applied launch.
                k = launchesAt(*rx.plan_, NodeClass::Rendered, seen, rx.stream_, k, Side::Renderer);
                rx.pos_ = rx.plan_->rateEnabled ? rx.pos_ + k : rx.loop_.next(rx.pos_, rx.pos_ + k);
                rx.stream_ += k;
                left -= k;
            }
            shared_.rendered.renderedStream_.store(rx.stream_, std::memory_order_release);
        }
        TransportSnapshot control;
        if (!readTransport(control, kRendererTransportTries)) continue;
        detail::Plan* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
        bool queuedRate = false;
        if (shared_.rate.rateScheduling_.load(std::memory_order_acquire)) {
            while (shared_.handoff.ratePlanRequests_.peek(plan)) {
                if (plan->handEpoch >= control.epoch) {
                    queuedRate = true;
                    break;
                }
                shared_.handoff.ratePlanRequests_.consume();
            }
            if (!queuedRate) plan = rx.plan_;
        }
        if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) &&
            control.seekSeq != rx.seekSeen_ && (!plan || plan->rateSeekSequence != control.seekSeq))
            continue;
        const bool seekReady =
            !plan || plan->rateSeekSequence == 0 ||
            (control.seekSeq >= plan->rateSeekSequence && control.epoch >= plan->handEpoch);
        const bool canonical = !rx.playing_ || !plan || !plan->rateEnabled ||
                               plan->rateSeekSequence != 0 || rx.stream_ % 64 == 0;
        const bool sourceSafe = !rx.playing_ || !rx.plan_ || !plan || plan->rateSeekSequence != 0 ||
                                !rx.plan_->rateEnabled || rx.pos_ >= rx.plan_->rateSafeDevice;
        bool adopt = plan != rx.plan_ && shared_.handoff.planHandoffs_.free() > 0 && seekReady &&
                     canonical && sourceSafe &&
                     (!plan || plan->generation != shared_.rate.rateReseekGeneration_.load(
                                                       std::memory_order_acquire));
        if (adopt && plan && plan->rateEnabled) {
            const auto ready =
                detail::rateAdoption(*plan, rx.plan_, rx.stream_, control.epoch,
                                     shared_.xport.wantPlaying_.load(std::memory_order_acquire));
            if (ready == detail::RateAdoption::Reseek) {
                shared_.rate.rateReseekGeneration_.store(plan->generation,
                                                         std::memory_order_release);
                notifyMain();
            }
            adopt = ready == detail::RateAdoption::Ready;
        }
        if (adopt) {
            adoptRendererSources(plan);
            if (plan) {
                if (shared_.xport.epoch_.load(std::memory_order_acquire) != seen) {
                    seen = relocate(seen);
                    plan->handContinuable = false;  // what was carried belongs to the old epoch
                }
                publishRendererPlan(*plan, seen, queuedRate);
            }
        } else if (rx.plan_) {
            detail::claimRackModules(rx.plan_->rendererModules, self);
            startFree(rx.processing_, &rx.plan_->rendererInstances,
                      self);  // let go by the callback
        }
        if (shared_.xport.epoch_.load(std::memory_order_acquire) != seen) seen = relocate(seen);
        if (rx.plan_ && rx.plan_->rateEnabled && rx.plan_->rateEpochSeekSequence != rx.seekSeen_)
            continue;
        if (const bool want = shared_.xport.wantPlaying_.load(std::memory_order_acquire);
            want != rx.playing_) {
            rx.playing_ = want;
            if (!want) resetOwned(rx.processing_, rx.plan_);  // no hanging notes
            // Starting: what ran while stopped (plugins, the Console 9 noise)
            // starts over, so playback is the offline render's.
            if (want && rx.plan_) {
                detail::locateClass(*rx.plan_, rx.pos_, false);
                resetOwned(rx.processing_, rx.plan_);
            }
            shared_.played.reportedPlaying_.store(rx.playing_);
            notifyMain();
        }
        const bool held = shared_.rendered.hold_.load(std::memory_order_acquire);
        if (held) shared_.rendered.holdSeen_.store(true, std::memory_order_release);
        // Stopped: the renderer's plugins keep running at the device's pace
        // (nothing plays): they load files, answer their editors and ring out
        // as hosts run them. Early requested blocks are at least 1 ms apart,
        // even when a plug-in requests the next block from inside process().
        const bool idleWork = !rx.playing_ && rx.plan_ && !held && !rx.plan_->rendererNodes.empty();
        const auto requested = [&] {
            if (idleWork)
                for (auto* instance : rx.plan_->rendererInstances)
                    if (instance->processRequested() || instance->needsAudioFlush()) return true;
            return false;
        };
        if (idleWork) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= stoppedRenderDeadline(idleNext, idleLast, requested())) {
                const auto patchSequence =
                    shared_.handoff.patchSeq_.load(std::memory_order_acquire);
                const bool ok = detail::processRendererBlock(
                    start_.workers_.get(), *rx.plan_, rx.pos_, block, self, &rx.loop_, false);
                if (!ok) {
                    shared_.counters.processErrors_.fetch_add(1);
                    notifyMain();
                }
                publishPluginOutputs(*rx.plan_, true, seen, rx.pos_, rx.stream_, patchSequence);
                // An early block replaces the next regular block; repeated
                // requests must not push its deadline ever farther ahead.
                idleNext = now < idleNext ? now + blockTime
                                          : std::max(idleNext, now - 4 * blockTime) + blockTime;
                idleLast = std::chrono::steady_clock::now();
            }
        }
        if (!rendererHasRoom(seen)) {
            const bool pendingBoundary = queuedRate && plan && plan->handEpoch == seen &&
                                         plan->rateSeekSequence == 0 && plan->handAt > rx.stream_;
            auto target = rendererSpaceTarget(seen);
            if (pendingBoundary)
                target =
                    std::min(target, std::max<std::int64_t>(0, plan->handAt - start_.aheadFrames_));
            shared_.rendered.rendererWakeAt_.store(target);
            // Seq-cst arm/stream handshake: either this observes consumption
            // before arming, or the callback observes the arm after publishing
            // consumption (and ring slots). No callback wakes below threshold.
            if (rendererHasRoom(seen) ||
                (pendingBoundary && playedStream(seen) + start_.aheadFrames_ >= plan->handAt))
                continue;
            const auto idleDue = stoppedRenderDeadline(idleNext, idleLast, requested());
            rt::waitUntil(shared_.rendered.rendererEvent_, event,
                          rendererDeadline(std::chrono::steady_clock::now(), idleDue, idleWork,
                                           rendererSafetyTimeout()));
            continue;
        }
        // Its leave of the epoch before still waits for the callback's end
        // and a launch of this epoch it has not switched falls in the next
        // block: it waits for the callback's next cycle, which records that
        // end and wakes it (round 209). Should the wait outlast what it has
        // rendered ahead while playing, the callback plays silence for the
        // frames it lacks and counts an anticipation miss (the capture is
        // not as heard); the launch still switches at its frame.
        // (Read before it decides: an entry after this read either settles
        // the leave below or makes awaitRendered wait for another look.)
        const std::uint64_t entered =
            shared_.played.heardEndsEntered_.load(std::memory_order_acquire);
        if (launchHeldByLeave(*rx.plan_, seen, rx.stream_, rx.stream_ + block)) {
            shared_.rendered.rendererHeldEntered_.store(entered, std::memory_order_release);
            shared_.rendered.rendererLaunchHeld_.store(true, std::memory_order_release);
            rt::waitUntil(shared_.rendered.rendererEvent_, event,
                          std::chrono::steady_clock::now() + rendererSafetyTimeout());
            continue;
        }
        shared_.rendered.rendererLaunchHeld_.store(false, std::memory_order_release);
        // A launch taken back at a relocation, placed again in this epoch at
        // a frame the main thread worked out as it relocated (round 227):
        // held before its first frame until it is placed there, while the
        // callback still has rendered frames to play (it wakes this as it
        // plays them all); else given up, counted, and placed later.
        if (launchHeldForAgain(*rx.plan_, seen, rx.stream_ + block, false)) {
            if (rx.stream_ > 0 && playedStream(seen) < rx.stream_) {
                // Held first, then armed (awaitRendered reads them the other
                // way round), with the callback's wake at what it has left.
                shared_.rendered.rendererAgainHeldAt_.store(event);
                shared_.rendered.rendererAgainHeld_.store(true);
                shared_.rendered.rendererWakeAt_.store(rx.stream_);
                // Seq-cst arm/stream handshake, as for room above.
                if (playedStream(seen) < rx.stream_) {
                    rt::waitUntil(shared_.rendered.rendererEvent_, event,
                                  std::chrono::steady_clock::now() + rendererSafetyTimeout());
                    continue;
                }
                shared_.rendered.rendererAgainHeld_.store(false);
            }
            (void)launchHeldForAgain(*rx.plan_, seen, rx.stream_ + block, true);
        }
        shared_.rendered.rendererAgainHeld_.store(false, std::memory_order_release);
        auto renderFrames = block;
        if (queuedRate && plan != rx.plan_ && plan->handEpoch == seen &&
            plan->rateSeekSequence == 0 && plan->handAt > rx.stream_)
            renderFrames =
                std::min(renderFrames, static_cast<std::uint32_t>(plan->handAt - rx.stream_));
        if (plan != rx.plan_ && plan && plan->rateEnabled && rx.stream_ % 64 != 0)
            renderFrames = std::min(renderFrames, static_cast<std::uint32_t>(64 - rx.stream_ % 64));
        std::uint32_t n = detail::rateUntil(*rx.plan_, rx.pos_, renderFrames, rx.loop_,
                                            NodeClass::Rendered);  // no chunk crosses a loop wrap
        n = launchesAt(*rx.plan_, NodeClass::Rendered, seen, rx.stream_, n,
                       Side::Renderer);  // or a launch
        const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
        const bool ok = [&] {
            BenchProbe::Timer timer(start_.options_.benchProbe, false, n);
            return detail::processRendererBlock(start_.workers_.get(), *rx.plan_, rx.pos_, n, self,
                                                &rx.loop_);
        }();
        if (!ok) {
            shared_.counters.processErrors_.fetch_add(1);
            notifyMain();
        }
        publishPluginOutputs(*rx.plan_, true, seen, rx.pos_, rx.stream_, patchSequence);
        auto fill = [&](detail::Chunk* c, const detail::Stereo& from) {
            if (ok) {
                std::copy_n(from.l.begin(), n, c->l.begin());
                std::copy_n(from.r.begin(), n, c->r.begin());
            } else {
                std::fill(c->l.begin(), c->l.end(), 0.0f);
                std::fill(c->r.begin(), c->r.end(), 0.0f);
            }
            c->epoch = seen;
            c->start = rx.pos_;
            c->stream = rx.stream_;
            c->frames = n;
            if (!c->timeline.empty()) {
                for (std::uint32_t i = 0; i <= n; ++i) {
                    c->timeline[i] = rx.plan_->rateSample(rx.pos_ + i);
                    c->rates[i] =
                        rx.plan_->rateEnabled
                            ? rx.plan_->timelines[0]->rate(rx.pos_ + i - rx.plan_->outputLatency)
                            : 1.;
                }
            }
        };
        // Recorded masters first (ADR-0057): the callback that sees this
        // block's frontier or root chunk then finds their chunk too.
        for (const detail::RecordTap& tap : rx.plan_->recordTaps)
            if (tap.ring >= 0) {
                detail::ChunkRing& ring =
                    *rx.plan_->recordRings[static_cast<std::size_t>(tap.ring)];
                fill(ring.slot(), detail::recordSignal(rx.plan_->nodes[tap.node]));
                ring.publish();
            }
        if (rx.plan_->split) {  // the frontier taps, for the callback's live nodes
            for (std::size_t j = 0; j < rx.plan_->frontier.size(); ++j) {
                const detail::Edge& e = rx.plan_->edges[rx.plan_->frontier[j]];
                fill(rx.plan_->frontierRings[j]->slot(), detail::edgeSignal(*rx.plan_, e));
                rx.plan_->frontierRings[j]->publish();
            }
        } else {  // the device's channels (ADR-0056)
            auto& output = rx.plan_->rateOutput ? *rx.plan_->rateOutput : *start_.ring_;
            detail::Chunk* c = output.slot();
            fill(c, rx.plan_->nodes[rx.plan_->mainMaster].post);
            std::array<float*, 64> channels{};
            const std::uint32_t width = std::min<std::uint32_t>(c->width(), 64);
            for (std::uint32_t ch = 0; ch < width; ++ch) channels[ch] = c->channel(ch);
            if (ok)
                detail::writeOutputs(*rx.plan_, channels.data(), width, 0, n);
            else
                for (std::uint32_t ch = 2; ch < width; ++ch) std::fill_n(channels[ch], n, 0.0f);
            output.publish();
        }
        // Metering (P5.3c): the renderer publishes what it just rendered, at
        // the same coordinates as the chunk it just handed over. The reader
        // holds these back until the callback has played them.
        if (ok && shared_.outputs.meters_)
            pushMeters(*shared_.outputs.meters_, *rx.plan_, rx.plan_->rendererMeterNodes, seen,
                       rx.stream_, n, true);
        const auto next = rx.plan_->rateEnabled ? rx.pos_ + n : rx.loop_.next(rx.pos_, rx.pos_ + n);
        if (detail::rateWrapped(*rx.plan_, rx.pos_, rx.pos_ + n, rx.loop_, false))
            detail::wrapTo(*rx.plan_, next, NodeClass::Rendered);
        rx.pos_ = next;
        rx.stream_ += n;
        shared_.rendered.renderedStream_.store(rx.stream_, std::memory_order_release);
    }
    // The renderer is its plugins' audio thread: stop them here.
    detail::adoptRackModules(rx.plan_ ? &rx.plan_->rendererModules : nullptr, nullptr, self);
    for (host::Instance* in : rx.processing_) {
        in->stopProcessing();
        in->setOwner(nullptr);
    }
    rx.processing_.clear();
    rx.playing_ = false;
    shared_.played.reportedPlaying_.store(false);
    shared_.shutdown.stoppedOnAudioThread_ = true;
    shared_.shutdown.shutDown_.store(true);
    notifyMain();
}

}  // namespace supple::engine
