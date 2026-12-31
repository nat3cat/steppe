// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/engine_impl.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <exception>
#include <map>
#include <utility>

#include "launcher/clip_launch.h"
#include "playback/plan.h"
#include "playrate/rate_sources.h"

namespace supple::engine {
namespace {
using Clock = detail::PlayrateClock;
using Timeline = detail::PlayrateTimeline;
using Played = detail::PlayedRateClock;
}  // namespace

Played Engine::Impl::readRateClock() const {
    Played::Words words{};
    static_assert(std::tuple_size_v<decltype(shared_.played.rateClockWords_)> ==
                  std::tuple_size_v<Played::Words>);
    for (;;) {
        const auto seq = shared_.played.rateClockSequence_.load(std::memory_order_acquire);
        if (seq & 1) {
            std::this_thread::yield();
            continue;
        }
        for (std::size_t i = 0; i < words.size(); ++i)
            words[i] = shared_.played.rateClockWords_[i].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq == shared_.played.rateClockSequence_.load(std::memory_order_relaxed)) break;
    }
    auto played = std::bit_cast<Played>(words);
    // The callback counts on from the epoch's start through a loop that moved:
    // the count, as that loop folds it (a rate plan seeded by it counts so itself).
    if (const auto& moved = control().loopMoved_; moved.epoch == played.epoch) {
        const auto& plans = control().plans_;
        if (std::none_of(plans.begin(), plans.end(), [&](const auto& p) {
                return p->generation == played.generation && p->rateEnabled;
            })) {
            played.clock.timeline -= double(moved.behind);
            played.loopStart = double(moved.loop.start);
            played.loopEnd = double(moved.loop.end);
            played.looping = moved.loop.active() && moved.from < moved.loop.end;
        }
    }
    return played;
}

void Engine::Impl::publishRateClock(detail::Plan& p, std::int64_t device, std::int64_t stream,
                                    std::uint64_t epoch, bool live) SUPPLE_RT {
    if (p.rateEnabled && (p.timelines[0]->scalarLate.load(std::memory_order_acquire) ||
                          p.timelines[1]->scalarLate.load(std::memory_order_acquire)))
        notifyMain();
    Clock::State clock;
    auto looping =
        callback().loopC_.active() && callback().rateEpochStart_ < double(callback().loopC_.end);
    if (p.rateEnabled) {
        const auto snapshot = p.timelines[live ? 1 : 0]->snapshot(device);
        clock = snapshot.clock;
        looping = snapshot.looping;
    } else
        clock.timeline = callback().rateEpochStart_ + double(stream);
    const Played published{.clock = clock,
                           .device = device,
                           .stream = stream,
                           .epoch = epoch,
                           .generation = p.generation,
                           .loopStart = double(callback().loopC_.start),
                           .loopEnd = double(callback().loopC_.end),
                           .looping = looping};
    const auto words = std::bit_cast<Played::Words>(published);
    const auto seq = shared_.played.rateClockSequence_.load(std::memory_order_relaxed);
    shared_.played.rateClockSequence_.store(seq + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    for (std::size_t i = 0; i < words.size(); ++i)
        shared_.played.rateClockWords_[i].store(words[i], std::memory_order_relaxed);
    shared_.played.rateClockSequence_.store(seq + 2, std::memory_order_release);
    // Where a glide has ended, service() may have a better plan for the rate (reloadIfNeeded).
    if (p.rateEnabled && device >= p.rateHandDevice && clock.scalar == clock.target &&
        clock.rampAt >= clock.rampFrames && clock.waitFrames == 0) {
        const CallbackState::RateRest rest{p.generation, epoch, clock.scalar};
        if (std::exchange(callback().rateRest_, rest) != rest) notifyMain();
    }
}

double Engine::Impl::effectivePlayrate() const {
    const detail::Plan* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    if (plan && plan->rateEnabled && !plan->syncRate && plan->timelines[0]->points().empty() &&
        !shared_.xport.wantPlaying_.load(std::memory_order_acquire))
        return plan->requestedScalar;
    return shared_.played.effectivePlayrate_.load(std::memory_order_relaxed);
}

bool Engine::Impl::applyScalarRate(detail::Plan& plan, double saved) {
    // A chasing sync plan plays the saved rate times the chase scale (ADR-0070).
    const auto value = plan.syncRate ? std::clamp(saved * control().syncScale_, .25, 4.) : saved;
    // A rate-enabled plan glides through exactly 1.0 like any other value (a
    // MIDI knob's centre lands there), on the converters it was compiled with.
    // A preserve-pitch plan compiled at exactly 1.0 reads its sources as tape
    // (exact at unity, plan_compile.cpp), unless it kept a glide's stretch
    // converters (loadNow): leaving 1.0 on tape needs the stretch converter,
    // so that prepares a plan, as leaving the unity bypass does.
    if (value != 1 && plan.masterPlayrate.preservePitch && !plan.rateStretch) return false;
    // So does leaving the rate that takes are read at as they were recorded, and, standing still,
    // coming to it. While it plays they are read so once it rests there (reloadIfNeeded).
    if (value != plan.requestedScalar && !plan.syncRate &&
        (plan.readsRecorded || (!shared_.xport.wantPlaying_.load(std::memory_order_acquire) &&
                                plan.couldReadRecorded(value))))
        return false;
    if (!std::isfinite(value) || value < .25 || value > 4) return false;
    if (value != plan.requestedScalar) {
        // Keep controls newer than the consumed anchor for structural prediction.
        const auto published = readRateClock();
        if (published.generation == plan.generation)
            std::erase_if(plan.scalarHistory,
                          [&](const auto& old) { return old.device <= published.device; });
        // A bounded queue never loses the final request: defer/coalesce only
        // on saturation, and retry from service once output advances.
        if (plan.timelines[0]->scalarEdits.free() == 0 ||
            plan.timelines[1]->scalarEdits.free() == 0 || plan.scalarHistory.size() == 1024) {
            control().rateDeferredDir_ = plan.projectDir;
            control().scalarPending_ = true;
            shared_.rate.rateDeferredWake_.store(true);
            return true;
        }
        auto& publication = *plan.scalarPublication;
        const auto sequence = publication.committed() + 1;

        // History storage is reserved before plan publication. Main can stall
        // anywhere from this frontier read to the commit below while the
        // executors play on: the publication then places the edit after what
        // they played meanwhile (detail::ScalarPublication), not late.
        auto frontier = std::max(
            {plan.timelines[0]->frontier(), plan.timelines[1]->frontier(), plan.rateSafeDevice});
        // A renderer behind its render-ahead target may catch up past a
        // frontier read now before it takes the edit, which would arrive late
        // and force a recovery seek. Place the edit beyond everything it may
        // render ahead of what the callback last played: the same point as
        // the frontier when the renderer is caught up.
        // With every node live (a sync plan) nothing renders ahead of the
        // callback, so the edit lands after the device's latency.
        if (start_.options_.anticipative &&
            published.epoch == shared_.xport.epoch_.load(std::memory_order_acquire) &&
            !plan.rendererNodes.empty()) {
            const auto rendered = published.device + start_.aheadFrames_;
            frontier = std::max(frontier, rendered + static_cast<std::int64_t>(plan.block) +
                                              detail::rateReserve(plan, rendered));
        }
        // A callback can free a whole device block at once. Allow one such
        // refill burst (and at least two canonical quanta) before the edit.
        const auto headroom = std::max({plan.block, start_.config_.blockSize, 128u});
        const auto device = (frontier + headroom + 63) / 64 * 64;
        // Each move ramps over half as long again as the audio played since
        // the previous one (at least one device block, at most 300 ms), so the
        // steps of a mouse drag or a MIDI knob join into one continuous ramp
        // that follows the hand, instead of short jumps with holds between
        // them: the next move normally arrives mid-ramp and continues from
        // there. A move after a pause takes the longest ramp. Played audio,
        // unlike the render frontier, advances with the device. The rate then
        // follows that chain of ramps through a 150 ms low-pass, which rounds
        // off the corners where one ramp meets the next: smoothness matters
        // more here than response.
        const auto epoch = shared_.xport.epoch_.load(std::memory_order_acquire);
        const auto heard = playedStream(epoch);
        const auto longest =
            std::max<std::int64_t>(detail::scalarRampFrames(plan.rate), plan.smoothFrames);
        const auto shortest = std::min<std::int64_t>(
            longest, std::max<std::int64_t>(plan.smoothFrames, start_.config_.blockSize));
        std::int64_t ramp = longest;
        if (control().scalarHeardEpoch_ == epoch && heard >= control().scalarHeard_)
            ramp = std::clamp((heard - control().scalarHeard_) * 3 / 2, shortest, longest);
        control().scalarHeard_ = heard;
        control().scalarHeardEpoch_ = epoch;
        const auto smoothing = detail::scalarSmoothingFrames(plan.rate);
        // Queued edits keep their order: none is proposed before the last.
        const auto proposal = std::max(device, publication.latest);
        const detail::ScalarRateEdit edit{proposal, value, sequence,
                                          static_cast<std::uint32_t>(ramp), smoothing};
        // Both queues had room above, so this slot's previous edit left both.
        publication.open(sequence);
        plan.timelines[0]->scalarEdits.push(edit);
        plan.timelines[1]->scalarEdits.push(edit);
        publication.commit(sequence);
        // The proposal moved past anything an executor played meanwhile, or
        // an executor's own placement if one met the edit first. History,
        // launch voiding and later predictions all use this winner.
        const auto placed = publication.resolve(sequence, proposal);
        publication.latest = placed;
        plan.scalarHistory.push_back({placed, value, 0, edit.rampFrames, smoothing});
        plan.requestedScalar = value;
        // Launches placed on the old trajectory past the edit move with it.
        launcher().scalarMoved(value, placed);
        // Stopped (the transport asked to stop), nothing is heard, so there is
        // nothing to glide from. A seek transport.stop prepared holds the old
        // rate, and the glide queued on it would play out after the play
        // start: the play prepares its seek again, at the new rate. The plan
        // stays.
        if (!shared_.xport.wantPlaying_.load(std::memory_order_acquire))
            control().preparedSeekStale_ = true;
    }
    control().scalarPending_ = false;
    wakeRenderer();
    return true;
}

void Engine::Impl::setSyncRate(double scale) {
    scale = std::isfinite(scale) ? std::clamp(scale, .25, 4.) : 1.;
    if (scale == control().syncScale_) return;
    control().syncScale_ = scale;
    launcher().capture().rateChanged();
    auto* p = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    // A plan compiled later takes the scale; this one gets a scalar control.
    if (!control().backend_ || !control().latest_ || !p || !p->syncRate) return;
    control().scalarPending_ = true;  // publish even though the saved rate is unchanged
    const auto dir = p->projectDir;
    const auto session = control().latest_;
    if (!tryLiveEdit(*session, dir)) control().scalarPending_ = false;
}

// The spare readers of `p` for a change of the trajectory: one per track, primed
// for the clip that will play at its switch, which the newest log entry predicts
// (from the log, never from live readers). Each retry primes again for its own
// switch, and its lead includes that cost.
void Engine::Impl::primeLaunchSpares(detail::Plan& p, std::uint64_t epoch, bool changed) {
    for (auto& node : p.nodes)
        for (auto& spare : node.launchSpares) spare.reset();
    if (!changed) return;
    // The executor can have applied a launch since the last service, including
    // while preparing a previous attempt at this transition.
    launcher().readAcks();
    const auto& log = launcher().log().entries();
    std::map<model::Id, detail::Node*> pending;
    for (auto& node : p.nodes)
        if (node.launchWarm > 0) pending.emplace(node.id, &node);
    for (auto i = log.size(); !pending.empty() && i-- > 0;) {
        const auto& e = log[i];
        if (e.epoch < epoch) break;
        if (e.epoch != epoch) continue;
        auto it = pending.find(e.track);
        if (it == pending.end()) continue;
        if (e.action == LaunchLogEntry::Action::Clip)
            detail::primeLaunchSpare(p, *it->second, launcher().playedIn(epoch, e), false);
        pending.erase(it);  // a stop or return masks earlier launches too
    }
    // The others play what they played before this epoch.
    for (const auto& [track, node] : pending)
        if (const LaunchLogEntry* e = launcher().playing(track);
            e && e->action == LaunchLogEntry::Action::Clip)
            detail::primeLaunchSpare(p, *node, launcher().playedIn(epoch, *e), true);
}

// The spare readers of `p` for its start at `hand`, in the epoch it begins (a
// play from stop, a seek, a loop change): for the tracks the callback runs, where
// priming their clips at the first block would cost it that block. The renderer
// has the time.
void Engine::Impl::primeStartSpares(detail::Plan& p, const RateHand& hand) {
    control().preparedSeekLaunches_ = launcher().made();
    for (auto& node : p.nodes) {
        if (node.launchWarm <= 0 || (start_.options_.anticipative && !node.live)) continue;
        for (const auto& start : launcher().startsWith(node.id, hand.device))
            detail::primeStartSpare(p, node, start.clip, start.anchorSample, start.as, hand.device);
    }
}

// How far the executors are in `epoch`: a plan can only take over later.
std::int64_t Engine::Impl::rateFrontier(std::uint64_t epoch) const {
    const auto consumed = playedStream(epoch);
    return start_.options_.anticipative &&
                   shared_.rendered.epochDone_.load(std::memory_order_acquire) == epoch
               ? std::max(consumed,
                          shared_.rendered.renderedStream_.load(std::memory_order_acquire))
               : consumed;
}

// `p` taking over from `previous`, which plays on until then: its sources
// primed on the old trajectory from `seed`, and `hand` moved later each time
// the preparation took longer than there was.
Status Engine::Impl::prepareRateHandover(detail::Plan& p, detail::Plan& previous,
                                         const Timeline::Snapshot& seed, std::uint64_t epoch,
                                         std::int64_t granularity, RateHand& hand) {
    const auto clockClass = start_.options_.anticipative ? 1u : 0u;
    const auto points = previous.rateEnabled ? previous.timelines[clockClass]->points()
                                             : std::vector<detail::RatePoint>{};
    Timeline old(p.timelines[0]->capacity(), seed.clock.target, points);
    old.seed(seed);
    for (const auto& edit : previous.scalarHistory)
        if (edit.device > seed.device) old.scalarEdits.push(edit);
    if (previous.rateEnabled) {
        old.inheritControls(*previous.timelines[clockClass]);
        const auto past = seed.device - p.rateDeviceMargin - 64;
        if (!old.copyPast(*previous.timelines[clockClass], past, seed.device))
            return Error("playrate.history",
                         "the edit needs more of the playrate's past than is kept", {},
                         "stop playback and try again");
    }
    // The old trajectory through the hand's window (configureRateTransition
    // extends it through the switch's).
    const auto window = [&] {
        old.ensure(hand.device + p.block + detail::rateReserve(p, hand.device));
    };
    for (int attempt = 0; attempt < 3; ++attempt) {
        const auto began = std::chrono::steady_clock::now();
        window();
        // A plan at unity wraps its device coordinate; a rate plan keeps it
        // monotonic from adoption on.
        if (attempt == 0 && !previous.rateEnabled) {
            const auto wrapped = static_cast<std::int64_t>(std::llround(old.position(hand.device)));
            const auto offset = wrapped - hand.device;
            hand.device = wrapped;
            old.seed(seed, offset);
            window();
        }
        p.rateOrigin = hand.device - hand.stream;
        const Status configured = detail::configureRateTransition(p, &previous, old, hand.device);
        primeLaunchSpares(
            p, epoch, configured && previous.rateEnabled && p.rateStretch && p.rateControlsChanged);
        const auto elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        control().ratePreparationSeconds_ =
            std::max(elapsed, control().ratePreparationSeconds_ * .9);
        if (!configured) return configured;
        std::int64_t reached = rateFrontier(epoch);
        if (control().lateAttemptsForTests_ > 0) {  // as if the renderer had passed the hand
            --control().lateAttemptsForTests_;
            reached = std::max(reached, hand.stream - granularity);
        }
        if (reached + granularity < hand.stream) return {};
        // Priming must finish before its scheduled boundary. A busy machine
        // can need more than the ordinary render horizon; predict farther ahead
        // and prepare again while old audio runs.
        const auto lead = static_cast<std::int64_t>(std::ceil(
                              (control().backend_->ownsThread() ? elapsed : 0) * p.rate * 2)) +
                          2 * granularity + 128;
        const auto from = hand.stream;
        hand.stream = (std::max(rateFrontier(epoch), reached) + lead + 63) / 64 * 64;
        hand.device += hand.stream - from;
        p.hand.at = hand.stream;
    }
    return Error("playrate.prepare_late", "the audio for the new playrate was not ready in time",
                 {}, "stop playback and try again");
}

Status Engine::Impl::prepareRatePlan(detail::Plan& p) {
    const auto transport = transportSnapshot();
    const auto& seek = control().rateSeekTarget_;
    p.hand.epoch = transport.epoch + (seek ? 1 : 0);
    p.rateSeekSequence = seek ? transport.seekSeq + 1 : 0;
    const auto published = readRateClock();
    auto seed = published.snapshot();
    if (published.generation == 0) seed.clock = Clock::State{};
    std::int64_t baseStream = published.stream;
    detail::Plan* previous = nullptr;
    for (const auto& candidate : control().plans_)
        if (candidate->generation == published.generation) previous = candidate.get();
    // Prepared trajectories form an ordered control history even before the
    // listener reaches them. Replacing pending plans would debounce a drag.
    if (control().ratePreparedTail_ &&
        control().ratePreparedTail_->preparedRateBoundary.epoch == transport.epoch &&
        control().ratePreparedTail_->generation > published.generation) {
        previous = control().ratePreparedTail_;
        seed = previous->rateControl[0];
        baseStream = previous->preparedRateBoundary.stream;
    } else if (!seek && published.epoch != transport.epoch &&
               shared_.xport.wantPlaying_.load(std::memory_order_acquire)) {
        // Relocated, and nothing of it was heard yet: what was published is
        // the song before that. The caller locates there instead.
        return Error("playrate.history", "playback has only just moved", {},
                     "try again in a moment");
    }
    p.rateFromGeneration = previous ? previous->generation : 0;
    p.rateFromUnity = !previous || !previous->rateEnabled;
    const bool playing = previous && shared_.xport.wantPlaying_.load(std::memory_order_acquire);
    // Rate-enabled render passes stop on the 64-frame grid even when the
    // graph's allocated block is larger. Unity still uses full render blocks.
    const std::int64_t granularity =
        previous && previous->rateEnabled
            ? 64
            : (start_.options_.anticipative ? start_.options_.renderBlock
                                            : start_.config_.blockSize);
    RateHand hand{playedStream(transport.epoch), seed.device};
    if (seek) {
        hand = {0, static_cast<std::int64_t>(std::llround(*seek))};
    } else if (playing) {
        const auto preparation = static_cast<std::int64_t>(
            std::ceil((control().backend_->ownsThread() ? control().ratePreparationSeconds_ : 0) *
                      start_.config_.sampleRate * 2));
        hand.stream = std::max({hand.stream + std::max<std::int64_t>(rateLead(), 64) + 64,
                                rateFrontier(transport.epoch) + preparation + 2 * granularity + 64,
                                baseStream + 64});
        hand.stream = (hand.stream + 63) / 64 * 64;
        hand.device = seed.device + hand.stream - baseStream;
    }
    p.hand.at = hand.stream;
    Status result;
    try {
        if (seek || !playing) {
            primeLaunchSpares(p, transport.epoch, false);
            const LoopRange loop = control().rateLoopTarget_.value_or(transport.loop);
            result = detail::prepareRateSources(p, hand.device, seek ? *seek : seed.clock.timeline,
                                                &loop);
            p.rateOrigin = hand.device - hand.stream;
            if (result && seek && p.rateStretch) primeStartSpares(p, hand);
        } else {
            result = prepareRateHandover(p, *previous, seed, transport.epoch, granularity, hand);
        }
        p.rateHandDevice = hand.device;
        p.preparedRateBoundary = {hand.stream, p.hand.epoch};
    } catch (const std::exception& error) {
        return Error("playrate.prepare", error.what(), {},
                     "reduce source/FX count and retry the transport request");
    }
    return result;
}

void Engine::Impl::retryScalarRate() {
    if (!control().latest_) return;
    bool late = false;
    for (const auto& p : control().plans_)
        if (p->rateEnabled)
            for (const auto& timeline : p->timelines)
                late |= timeline->scalarLate.exchange(false, std::memory_order_acq_rel);
    if (late) seekToRecover();
    if (control().scalarPending_) {
        const auto session = control().latest_;
        const auto dir = control().rateDeferredDir_;
        tryLiveEdit(*session, dir);
    }
}

void Engine::Impl::recoverRate() {
    const auto reseek = shared_.rate.rateReseekGeneration_.load(std::memory_order_acquire);
    if (reseek == 0 || reseek == control().rateReseekServiced_) return;
    control().rateReseekServiced_ = reseek;
    const auto* requested = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    // A newer prepared locate supersedes the failed queue entry. Ordinary
    // edits remain ordered behind it, so recover with the latest model.
    if (control().latest_ && requested &&
        (requested->generation == reseek || requested->rateSeekSequence == 0))
        seekToRecover();
}

void Engine::Impl::seekToRecover() {
    if (const auto ready = prepareSeek(transport().seconds); !ready)
        control().warnings_.push_back("playback could not pick up the new playrate: " +
                                      ready.error().toString());
}

std::int64_t Engine::Impl::rateLead() const SUPPLE_RT {
    return start_.options_.anticipative
               ? shared_.rendered.primeAhead_.load(std::memory_order_relaxed)
               : static_cast<std::int64_t>(start_.deviceRate_.load(std::memory_order_relaxed) *
                                           start_.options_.renderAheadMs / 1000.);
}

bool Engine::Impl::ratePassed(std::uint64_t epoch, std::int64_t stream) const SUPPLE_RT {
    return shared_.rate.rateSafeEpoch_.load(std::memory_order_acquire) != epoch ||
           stream + rateLead() >= shared_.rate.rateSafeStream_.load(std::memory_order_acquire);
}

void Engine::Impl::wakeDeferredEdit(std::uint64_t epoch, std::int64_t stream) SUPPLE_RT {
    // Sequentially consistent with the store of the position and the main
    // thread's request: one of the two sees the other's.
    if (!shared_.rate.rateDeferredWake_.load() || !ratePassed(epoch, stream) ||
        !shared_.rate.rateDeferredWake_.exchange(false))
        return;
    notifyMain();
    actAsMain(shared_.testHooks.deferredWoken);
}

void Engine::Impl::askReseek(const detail::Plan& plan) SUPPLE_RT {
    // The renderer and the callback may both ask; the newer plan stands.
    auto& asked = shared_.rate.rateReseekGeneration_;
    std::uint64_t seen = asked.load(std::memory_order_relaxed);
    while (seen < plan.generation &&
           !asked.compare_exchange_weak(seen, plan.generation, std::memory_order_acq_rel)) {
    }
    notifyMain();
}

void Engine::Impl::missedEpoch(const detail::Plan& plan) SUPPLE_RT {
    if (&plan == shared_.handoff.latestPlan_.load(std::memory_order_acquire)) askReseek(plan);
}

bool Engine::Impl::rateBusy() const {
    const auto epoch = shared_.xport.epoch_.load(std::memory_order_acquire);
    return shared_.xport.wantPlaying_.load(std::memory_order_acquire) &&
           !ratePassed(epoch, playedStream(epoch));
}

void Engine::Impl::compileDeferredEdit() {
    if (!control().rateDeferred_ || !control().latest_) return;
    // Asked for again each time, and before the position is read: too early,
    // whatever woke the main thread, it is woken once more.
    shared_.rate.rateDeferredWake_.store(true);
    if (rateBusy()) return;
    const auto session = control().latest_;  // load() replaces latest_
    const auto dir = control().rateDeferredDir_;
    control().rateDeferred_ = false;
    if (const auto loaded = load(*session, dir); !loaded)
        control().warnings_.push_back("an edit could not be played: " + loaded.error().toString() +
                                      "; it never played: you hear the project as it was before");
}

}  // namespace supple::engine
