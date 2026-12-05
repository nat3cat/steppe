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
    // The newest epoch with its own seek and loop (never a loop or seek of a
    // later epoch paired with this one). Bounded like the callback's read: the
    // renderer is its plugins' audio thread, so it never waits for the main
    // thread to finish a write. A write in progress leaves this pass without
    // relocating (the epoch still differs from `seen`, so the loop tries again
    // after publication wakes it).
    TransportSnapshot t;
    if (!readTransport(t, kRendererTransportTries)) return previous;
    const std::uint64_t epoch = t.epoch;
    // What it applied ahead of the listener in `previous` (ADR-0097, dated
    // 2026-11-26): the frames heard there are final once the callback has
    // entered the new epoch, so it waits for that here on a seek as well
    // (bounded, as for a pause below); a manual backend's callback runs only
    // when its caller says, so its count is final already. Only its own
    // nodes: on a split plan the live ones are the callback's, which writes
    // their records as it adopts a plan (carryLaunchUndos), and the renderer
    // takes back only its own (takeBackNodes, class 0).
    const bool undos =
        plan_ && std::any_of(plan_->nodes.begin(), plan_->nodes.end(), [&](const detail::Node& n) {
            return (!plan_->split || !n.live) && n.launchUndoCount > 0;
        });
    if (t.seekSeq != seekSeen_) {
        seekSeen_ = t.seekSeq;
        pos_ = t.seekSample;
        if (undos && control_.backend_->ownsThread() &&
            !control_.rendererLeaveLateForTests_.load(std::memory_order_relaxed)) {
            const auto deadline = std::chrono::steady_clock::now() + rendererSafetyTimeout();
            for (;;) {
                const auto event = shared_.rendered.rendererEvent_.load(std::memory_order_acquire);
                if (shared_.played.rtEpochSeen_.load(std::memory_order_acquire) >= epoch ||
                    shared_.shutdown.rendererQuit_.load())
                    break;
                if (!rt::waitUntil(shared_.rendered.rendererEvent_, event, deadline)) break;
            }
        }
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
        // changes, the fallback (epochStartLocal_, the renderer's epoch start)
        // would jump playback back by up to the render-ahead span.
        if (control_.backend_->ownsThread()) {
            const auto safety = shared_.xport.wantPlaying_.load(std::memory_order_acquire)
                                    ? rendererSafetyTimeout()
                                    : std::chrono::seconds(1);
            const auto deadline = std::chrono::steady_clock::now() + safety;
            for (;;) {
                const auto event = shared_.rendered.rendererEvent_.load(std::memory_order_acquire);
                if (shared_.played.rtEpochSeen_.load(std::memory_order_acquire) >= epoch ||
                    shared_.shutdown.rendererQuit_.load())
                    break;
                if (!rt::waitUntil(shared_.rendered.rendererEvent_, event, deadline)) break;
            }
        }
        pos_ = playedPosition(previous, epochStartLocal_);
    }
    // Where hearing ended in the epoch left: the callback's end once it has
    // left it; with a manual backend, whose callback runs only when told,
    // what it consumed is final already. Unknown (the wait timed out, or the
    // test hook): settled once the callback's end is known, nothing applied
    // or taken back until then (settleLeave; round 201 F2).
    std::optional<std::int64_t> leftEnd;
    if (control_.rendererLeaveLateForTests_.load(std::memory_order_relaxed))
        leftEnd = std::nullopt;
    else if (!control_.backend_->ownsThread())
        leftEnd = playedStream(previous);
    else
        leftEnd = heardEnd(previous);
    if (render_.launchLeavePending_ != UINT64_MAX) {
        // Still waiting for an earlier leave's verdicts: it applied nothing
        // since, so its records are that epoch's (settled first). It left
        // this one too, having applied nothing there (round 205 F3); the
        // late span moves on to the epoch it goes on in, once it renders
        // there before the leave settles (launchesAt; round 209).
        markLeft(kRendererBit, previous, epoch);
        render_.launchLeaveUndos_ = true;  // marked as before, whatever it left behind
    } else if (leftEnd) {
        shared_.launch.launchLeftEpoch_[Side::Renderer] = previous;
        shared_.launch.launchLeftEnd_[Side::Renderer] = *leftEnd;
        leaveLaunchEpoch(kRendererBit, plan_, previous, *leftEnd);
        if (plan_) takeBackNodes(*plan_, NodeClass::Rendered, previous, *leftEnd);
        markLeft(kRendererBit, previous, epoch);
    } else {
        render_.launchLeavePending_ = previous;
        // What it renders before the leave settles may still hold a switch
        // that was not heard: a capture over those frames is not as heard
        // (marked as it renders them, launchesAt: a leave that settles first,
        // as at a play start the renderer holds for, renders none; round 209).
        render_.launchLeaveUndos_ = undos;
    }
    if (plan_) {
        detail::locateClass(*plan_, pos_, false);
        resetOwned(processing_, plan_);
    }
    shared_.rendered.rendererLaunchHeld_.store(false,
                                               std::memory_order_release);  // re-decided from here
    epochStartLocal_ = pos_;
    shared_.rendered.epochStart_.store(pos_);
    streamLocal_ = 0;
    shared_.rendered.renderedStream_.store(0, std::memory_order_release);
    loopR_ = t.loop;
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
    if (target == INT64_MAX || playedStream(callback_.rtEpoch_) < target) return;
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
    if (playing_ && plan_ && !shared_.rendered.hold_.load(std::memory_order_acquire) &&
        (!plan_->split || plan_->feedsCallback()))
        return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(0.5 * static_cast<double>(start_.aheadFrames_) /
                                          start_.config_.sampleRate));
    return std::chrono::seconds(1);
}

std::int64_t Engine::rendererSpaceTarget(std::uint64_t epoch) const {
    if (!playing_ || !plan_ || shared_.rendered.hold_.load(std::memory_order_acquire) ||
        streamLocal_ >= shared_.rendered.holdFrom_.load(std::memory_order_acquire) ||
        (plan_->split && !plan_->feedsCallback()))
        return INT64_MAX;
    // The horizon allows another whole render block once ahead < aheadFrames_.
    auto target = streamLocal_ - start_.aheadFrames_ + 1;
    const auto requireSlot = [&](const detail::ChunkRing& ring) {
        const auto w = ring.write.load(std::memory_order_relaxed);
        const auto r = ring.read.load(std::memory_order_acquire);
        if (w - r <= ring.mask) return;
        const auto& front = ring.chunks[r & ring.mask];
        // Old epochs are dropped by the next callback, even without playback.
        target = std::max(target, front.epoch == epoch ? front.stream + front.frames : 0);
    };
    if (plan_->split) {
        for (const auto& ring : plan_->frontierRings) requireSlot(*ring);
    } else {
        requireSlot(plan_->rateOutput ? *plan_->rateOutput : *start_.ring_);
    }
    for (const auto& ring : plan_->recordRings) requireSlot(*ring);  // ADR-0057
    return target;
}

bool Engine::rendererHasRoom(std::uint64_t epoch) const {
    // Read consumption first, including after arming a callback wake.
    const auto played = playedStream(epoch);
    if (!playing_ || !plan_ || shared_.rendered.hold_.load(std::memory_order_acquire) ||
        streamLocal_ >= shared_.rendered.holdFrom_.load(std::memory_order_acquire) ||
        streamLocal_ - played >= start_.aheadFrames_)
        return false;
    for (const auto& ring : plan_->recordRings)  // recorded masters (ADR-0057)
        if (!ring->slot()) return false;
    if (plan_->split) {
        if (!plan_->feedsCallback()) return false;
        for (const auto& ring : plan_->frontierRings)
            if (!ring->slot()) return false;
        return true;
    }
    return (plan_->rateOutput ? plan_->rateOutput->slot() : start_.ring_->slot()) != nullptr;
}

// Both halves of adoption follow the callback's RT rules. Transport relocation
// between them may wait for the callback's epoch acknowledgement; source/graph
// preparation never belongs to either half.
void Engine::adoptRendererSources(detail::Plan* next) SUPPLE_RT {
    // Continuable only while playing, from a plan of the same kind: two unity
    // plans, or two rate plans adopted at their prepared boundary without a
    // seek (rateAdoption is Ready only at stream == handAt, where
    // rateHandDevice is this renderer's own device position, so pos_ below
    // stays put). Between unity and rate the device coordinate changes.
    const bool sameKind = plan_ && next && plan_->rateEnabled == next->rateEnabled;
    const bool continuable =
        sameKind && playing_ &&
        (!next->rateEnabled || (next->rateSeekSequence == 0 && streamLocal_ == next->handAt &&
                                pos_ == next->rateHandDevice));
    if (plan_ && next) {
        detail::carryRateSources(*plan_, *next, NodeClass::Rendered);
        detail::carryMix(*plan_, *next, NodeClass::Rendered);
        // A node moving into the live region: the callback may continue it
        // from the handoff, where this renderer stopped, with its voices,
        // delay lines, console state and plug-in state (not reset). Its share
        // of `next` is untouched until the handoff is published below.
        if (continuable) detail::carryMix(*plan_, *next, NodeClass::Live, NodeClass::Rendered);
    }
    if (next) next->handContinuable = next->liveCarried = continuable;
    detail::adoptRackModules(plan_ ? &plan_->rendererModules : nullptr,
                             next ? &next->rendererModules : nullptr, &processing_);
    adoptShare(processing_, next ? &next->rendererInstances : nullptr, &processing_,
               continuable ? &next->liveInstances : nullptr);
    plan_ = next;
    if (next && next->rateEnabled) pos_ = next->rateHandDevice;
}

void Engine::publishRendererPlan(detail::Plan& next, std::uint64_t epoch,
                                 bool queuedRate) SUPPLE_RT {
    detail::locateClass(next, pos_, false, false);
    if (next.rateEnabled) {
        if (!playing_) streamLocal_ = next.handAt;
    } else {
        next.handAt = streamLocal_;  // unity handoff, renderer -> callback only
        next.handEpoch = epoch;
    }
    if (queuedRate) shared_.handoff.ratePlanRequests_.consume();
    // Its returns, before the callback can see the plan (the live nodes
    // carried from this renderer's included).
    ackReturns(next, NodeClass::All, Side::Renderer, epoch, streamLocal_);
    // Queued for the callback before the adoption is reported, so a caller
    // of awaitPlan() knows the callback's next cycle takes it.
    shared_.handoff.planHandoffs_.push(&next);  // space checked before adoption
    shared_.handoff.stoppedGen_.store(next.generation, std::memory_order_release);
    shared_.handoff.handPlan_.store(&next, std::memory_order_release);
    notifyMain();
}

void Engine::rendererLoop(std::uint64_t seen) {
    const std::uint32_t block = start_.options_.renderBlock;
    const auto blockTime = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(static_cast<double>(block) / start_.config_.sampleRate));
    auto idleNext = std::chrono::steady_clock::now();  // the next stopped block
    auto idleLast = idleNext - std::chrono::milliseconds(1);
    const void* self = &processing_;
    for (;;) {
        // Observe the notification before every predicate. A publication during
        // this pass changes the word, so FUTEX_WAIT cannot miss its wake.
        const auto event = shared_.rendered.rendererEvent_.load(std::memory_order_acquire);
        if (shared_.shutdown.rendererQuit_.load(std::memory_order_acquire)) break;
        shared_.rendered.rendererWakeAt_.store(INT64_MAX);
        // Held only while its leave is pending and it waits below: a wake
        // (awaitRendered's) leaves it held until it renders or relocates,
        // and a settled leave (a stop, a relocation) ends it (round 211).
        if (render_.launchLeavePending_ == UINT64_MAX)
            shared_.rendered.rendererLaunchHeld_.store(false, std::memory_order_release);
        shared_.rendered.rendererAgainHeld_.store(false, std::memory_order_release);
        if (playing_ && plan_ && plan_->split && !plan_->feedsCallback()) {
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
                pending->rateSeekSequence == 0 && pending->handAt >= streamLocal_)
                target = std::min(target, pending->handAt);
            for (std::int64_t left = target - streamLocal_; left > 0;) {
                auto k = detail::rateUntil(
                    *plan_, pos_,
                    static_cast<std::uint32_t>(std::min<std::int64_t>(left, plan_->block)), loopR_,
                    NodeClass::Rendered);
                // The launch queue still hears from this executor: its
                // horizon, and that it has nothing of an applied launch.
                k = launchesAt(*plan_, NodeClass::Rendered, seen, streamLocal_, k, Side::Renderer);
                pos_ = plan_->rateEnabled ? pos_ + k : loopR_.next(pos_, pos_ + k);
                streamLocal_ += k;
                left -= k;
            }
            shared_.rendered.renderedStream_.store(streamLocal_, std::memory_order_release);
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
            if (!queuedRate) plan = plan_;
        }
        if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) &&
            control.seekSeq != seekSeen_ && (!plan || plan->rateSeekSequence != control.seekSeq))
            continue;
        const bool seekReady =
            !plan || plan->rateSeekSequence == 0 ||
            (control.seekSeq >= plan->rateSeekSequence && control.epoch >= plan->handEpoch);
        const bool canonical = !playing_ || !plan || !plan->rateEnabled ||
                               plan->rateSeekSequence != 0 || streamLocal_ % 64 == 0;
        const bool sourceSafe = !playing_ || !plan_ || !plan || plan->rateSeekSequence != 0 ||
                                !plan_->rateEnabled || pos_ >= plan_->rateSafeDevice;
        bool adopt = plan != plan_ && shared_.handoff.planHandoffs_.free() > 0 && seekReady &&
                     canonical && sourceSafe &&
                     (!plan || plan->generation != shared_.rate.rateReseekGeneration_.load(
                                                       std::memory_order_acquire));
        if (adopt && plan && plan->rateEnabled) {
            const auto ready =
                detail::rateAdoption(*plan, plan_, streamLocal_, control.epoch,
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
        } else if (plan_) {
            detail::claimRackModules(plan_->rendererModules, self);
            startFree(processing_, &plan_->rendererInstances, self);  // let go by the callback
        }
        if (shared_.xport.epoch_.load(std::memory_order_acquire) != seen) seen = relocate(seen);
        if (plan_ && plan_->rateEnabled && plan_->rateEpochSeekSequence != seekSeen_) continue;
        if (const bool want = shared_.xport.wantPlaying_.load(std::memory_order_acquire);
            want != playing_) {
            playing_ = want;
            if (!want) resetOwned(processing_, plan_);  // no hanging notes
            // Starting: what ran while stopped (plugins, the Console 9 noise)
            // starts over, so playback is the offline render's.
            if (want && plan_) {
                detail::locateClass(*plan_, pos_, false);
                resetOwned(processing_, plan_);
            }
            shared_.played.reportedPlaying_.store(playing_);
            notifyMain();
        }
        const bool held = shared_.rendered.hold_.load(std::memory_order_acquire);
        if (held) shared_.rendered.holdSeen_.store(true, std::memory_order_release);
        // Stopped: the renderer's plugins keep running at the device's pace
        // (nothing plays): they load files, answer their editors and ring out
        // as hosts run them. Early requested blocks are at least 1 ms apart,
        // even when a plug-in requests the next block from inside process().
        const bool idleWork = !playing_ && plan_ && !held && !plan_->rendererNodes.empty();
        const auto requested = [&] {
            if (idleWork)
                for (auto* instance : plan_->rendererInstances)
                    if (instance->processRequested() || instance->needsAudioFlush()) return true;
            return false;
        };
        if (idleWork) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= stoppedRenderDeadline(idleNext, idleLast, requested())) {
                const auto patchSequence =
                    shared_.handoff.patchSeq_.load(std::memory_order_acquire);
                const bool ok = detail::processRendererBlock(start_.workers_.get(), *plan_, pos_,
                                                             block, self, &loopR_, false);
                if (!ok) {
                    shared_.counters.processErrors_.fetch_add(1);
                    notifyMain();
                }
                publishPluginOutputs(*plan_, true, seen, pos_, streamLocal_, patchSequence);
                // An early block replaces the next regular block; repeated
                // requests must not push its deadline ever farther ahead.
                idleNext = now < idleNext ? now + blockTime
                                          : std::max(idleNext, now - 4 * blockTime) + blockTime;
                idleLast = std::chrono::steady_clock::now();
            }
        }
        if (!rendererHasRoom(seen)) {
            const bool pendingBoundary = queuedRate && plan && plan->handEpoch == seen &&
                                         plan->rateSeekSequence == 0 && plan->handAt > streamLocal_;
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
        if (launchHeldByLeave(*plan_, seen, streamLocal_, streamLocal_ + block)) {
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
        if (launchHeldForAgain(*plan_, seen, streamLocal_ + block, false)) {
            if (streamLocal_ > 0 && playedStream(seen) < streamLocal_) {
                // Held first, then armed (awaitRendered reads them the other
                // way round), with the callback's wake at what it has left.
                shared_.rendered.rendererAgainHeldAt_.store(event);
                shared_.rendered.rendererAgainHeld_.store(true);
                shared_.rendered.rendererWakeAt_.store(streamLocal_);
                // Seq-cst arm/stream handshake, as for room above.
                if (playedStream(seen) < streamLocal_) {
                    rt::waitUntil(shared_.rendered.rendererEvent_, event,
                                  std::chrono::steady_clock::now() + rendererSafetyTimeout());
                    continue;
                }
                shared_.rendered.rendererAgainHeld_.store(false);
            }
            (void)launchHeldForAgain(*plan_, seen, streamLocal_ + block, true);
        }
        shared_.rendered.rendererAgainHeld_.store(false, std::memory_order_release);
        auto renderFrames = block;
        if (queuedRate && plan != plan_ && plan->handEpoch == seen && plan->rateSeekSequence == 0 &&
            plan->handAt > streamLocal_)
            renderFrames =
                std::min(renderFrames, static_cast<std::uint32_t>(plan->handAt - streamLocal_));
        if (plan != plan_ && plan && plan->rateEnabled && streamLocal_ % 64 != 0)
            renderFrames =
                std::min(renderFrames, static_cast<std::uint32_t>(64 - streamLocal_ % 64));
        std::uint32_t n = detail::rateUntil(*plan_, pos_, renderFrames, loopR_,
                                            NodeClass::Rendered);  // no chunk crosses a loop wrap
        n = launchesAt(*plan_, NodeClass::Rendered, seen, streamLocal_, n,
                       Side::Renderer);  // or a launch
        const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
        const bool ok = [&] {
            BenchProbe::Timer timer(start_.options_.benchProbe, false, n);
            return detail::processRendererBlock(start_.workers_.get(), *plan_, pos_, n, self,
                                                &loopR_);
        }();
        if (!ok) {
            shared_.counters.processErrors_.fetch_add(1);
            notifyMain();
        }
        publishPluginOutputs(*plan_, true, seen, pos_, streamLocal_, patchSequence);
        auto fill = [&](detail::Chunk* c, const detail::Stereo& from) {
            if (ok) {
                std::copy_n(from.l.begin(), n, c->l.begin());
                std::copy_n(from.r.begin(), n, c->r.begin());
            } else {
                std::fill(c->l.begin(), c->l.end(), 0.0f);
                std::fill(c->r.begin(), c->r.end(), 0.0f);
            }
            c->epoch = seen;
            c->start = pos_;
            c->stream = streamLocal_;
            c->frames = n;
            if (!c->timeline.empty()) {
                for (std::uint32_t i = 0; i <= n; ++i) {
                    c->timeline[i] = plan_->rateSample(pos_ + i);
                    c->rates[i] = plan_->rateEnabled
                                      ? plan_->timelines[0]->rate(pos_ + i - plan_->outputLatency)
                                      : 1.;
                }
            }
        };
        // Recorded masters first (ADR-0057): the callback that sees this
        // block's frontier or root chunk then finds their chunk too.
        for (const detail::RecordTap& tap : plan_->recordTaps)
            if (tap.ring >= 0) {
                detail::ChunkRing& ring = *plan_->recordRings[static_cast<std::size_t>(tap.ring)];
                fill(ring.slot(), detail::recordSignal(plan_->nodes[tap.node]));
                ring.publish();
            }
        if (plan_->split) {  // the frontier taps, for the callback's live nodes
            for (std::size_t j = 0; j < plan_->frontier.size(); ++j) {
                const detail::Edge& e = plan_->edges[plan_->frontier[j]];
                fill(plan_->frontierRings[j]->slot(), detail::edgeSignal(*plan_, e));
                plan_->frontierRings[j]->publish();
            }
        } else {  // the device's channels (ADR-0056)
            auto& output = plan_->rateOutput ? *plan_->rateOutput : *start_.ring_;
            detail::Chunk* c = output.slot();
            fill(c, plan_->nodes[plan_->mainMaster].post);
            std::array<float*, 64> channels{};
            const std::uint32_t width = std::min<std::uint32_t>(c->width(), 64);
            for (std::uint32_t ch = 0; ch < width; ++ch) channels[ch] = c->channel(ch);
            if (ok)
                detail::writeOutputs(*plan_, channels.data(), width, 0, n);
            else
                for (std::uint32_t ch = 2; ch < width; ++ch) std::fill_n(channels[ch], n, 0.0f);
            output.publish();
        }
        // Metering (P5.3c): the renderer publishes what it just rendered, at
        // the same coordinates as the chunk it just handed over. The reader
        // holds these back until the callback has played them.
        if (ok && shared_.outputs.meters_)
            pushMeters(*shared_.outputs.meters_, *plan_, plan_->rendererMeterNodes, seen,
                       streamLocal_, n, true);
        const auto next = plan_->rateEnabled ? pos_ + n : loopR_.next(pos_, pos_ + n);
        if (detail::rateWrapped(*plan_, pos_, pos_ + n, loopR_, false))
            detail::wrapTo(*plan_, next, NodeClass::Rendered);
        pos_ = next;
        streamLocal_ += n;
        shared_.rendered.renderedStream_.store(streamLocal_, std::memory_order_release);
    }
    // The renderer is its plugins' audio thread: stop them here.
    detail::adoptRackModules(plan_ ? &plan_->rendererModules : nullptr, nullptr, self);
    for (host::Instance* in : processing_) {
        in->stopProcessing();
        in->setOwner(nullptr);
    }
    processing_.clear();
    playing_ = false;
    shared_.played.reportedPlaying_.store(false);
    shared_.shutdown.stoppedOnAudioThread_ = true;
    shared_.shutdown.shutDown_.store(true);
    notifyMain();
}

}  // namespace supple::engine
