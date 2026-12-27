// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// External sync in the engine (ADR-0070): the runtime the callback runs, its
// configuration and its status.
#include "playback/engine_impl.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <type_traits>

#include "playback/plan.h"
#include "sync/sync_runtime.h"

namespace supple::engine {

void Engine::Impl::sayFarewell() SUPPLE_RT {
    if (!callback().syncRt_) return;
    callback().syncRt_->farewell(&start_.midiSource_->midi(), shared_.sync.syncOutSent_.data(),
                                 shared_.sync.syncOutDropped_.data());
    shared_.sync.syncTransportRunning_.store(false, std::memory_order_relaxed);
}

// External sync: after the transport's work, so the LTC output replaces
// its channel after the masters are written, and the tracker sees the
// timeline this cycle played.
void Engine::Impl::runSync(const float* const* in, float* const* out, std::uint32_t frames,
                           double timelineBefore, std::int64_t streamBefore,
                           std::uint64_t epochBefore, bool playingBefore) SUPPLE_RT {
    detail::SyncRuntime* rt = callback().syncRt_;
    if (!rt) return;
    const double rate = start_.deviceRate_.load(std::memory_order_relaxed);
    const double after = shared_.played.rtTimeline_.load(std::memory_order_relaxed);
    const auto epochAfter = shared_.played.timelineEpoch_.load(std::memory_order_acquire);
    // The timeline is published only for a cycle that played.
    const bool playing =
        callback().xport_.want && !shared_.count.counting_.load(std::memory_order_relaxed) &&
        epochAfter == callback().rtEpoch_ && (after != timelineBefore || epochAfter != epochBefore);
    double before = timelineBefore;
    // Wraps inside the cycle: the timeline ran from `before` to the loop's end, and
    // so often from its start on, that all of it is as long as the song that was
    // played. (That loop's: another may have been taken since, within the cycle.)
    const LoopRange& last = callback().wrapLoop_;
    const bool goesOn = playing && playingBefore && epochAfter == epochBefore;
    std::int64_t wraps = 0;
    if (goesOn && last.active() && before <= static_cast<double>(last.end) &&
        after >= static_cast<double>(last.start)) {
        const std::int64_t stream = shared_.played.rtStream_.load(std::memory_order_relaxed);
        const double song = static_cast<double>(stream - streamBefore) *
                            shared_.played.effectivePlayrate_.load(std::memory_order_relaxed);
        wraps = std::max<std::int64_t>(
            std::llround((song - (after - before)) / static_cast<double>(last.end - last.start)),
            after < before ? 1 : 0);
    }
    const LoopRange& loop = wraps > 0 ? last : callback().loopC_;
    if (wraps == 0 && (!goesOn || !(after >= before)))
        before = after - static_cast<double>(frames);  // a start or seek
    detail::SyncCycle c;
    c.in = in;
    c.inputs = start_.deviceInputs_;
    c.out = out;
    c.outputs = start_.deviceOutputs_;
    c.frames = frames;
    if (start_.midiSource_) c.midi = start_.midiSource_->midi().sync();
    c.device = callback().syncDevice_;
    c.playing = playing;
    c.timelineStart = playing ? before / rate : after / rate;
    c.timelineEnd = after / rate;
    c.wraps = wraps;
    c.loopActive = loop.active();
    c.loopStart = static_cast<double>(loop.start) / rate;
    c.loopEnd = static_cast<double>(loop.end) / rate;
    c.planLatency = shared_.sync.syncPlanLatency_.load(std::memory_order_relaxed);
    c.audioLead = shared_.sync.syncAudioLead_.load(std::memory_order_relaxed);
    c.outputLatency = shared_.sync.syncOutputLatency_.load(std::memory_order_relaxed);
    c.inputLatency = shared_.sync.syncInputLatency_.load(std::memory_order_relaxed);
    const detail::Plan* p =
        start_.ring_ ? exec(Executor::Live).plan_ : exec(Executor::Callback).plan_;
    c.timeMap = p ? p->timeMap.get() : nullptr;
    c.midiOut = start_.midiSource_ ? &start_.midiSource_->midi() : nullptr;
    c.outSent = shared_.sync.syncOutSent_.data();
    c.outDropped = shared_.sync.syncOutDropped_.data();
    callback().syncPlayed_ = playing;
    if (rt->process(c)) notifyMain();
    shared_.sync.syncTransportRunning_.store(rt->transportRunning(), std::memory_order_release);
    publishSyncStatus(rt->status());
}

// The status travels as words; copying it bytewise is sound.
static_assert(std::is_trivially_copyable_v<SyncStatus>);

static_assert(std::atomic<double>::is_always_lock_free);  // deviceRate_, read by the callback

void Engine::Impl::publishSyncStatus(const SyncStatus& status) SUPPLE_RT {
    std::array<std::uint64_t, kSyncWords> words{};
    std::memcpy(words.data(), &status, sizeof status);
    const auto seq = shared_.sync.syncSeq_.load(std::memory_order_relaxed);
    shared_.sync.syncSeq_.store(seq + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    for (std::size_t i = 0; i < words.size(); ++i)
        shared_.sync.syncWords_[i].store(words[i], std::memory_order_relaxed);
    shared_.sync.syncSeq_.store(seq + 2, std::memory_order_release);
}

SyncStatus Engine::Impl::syncStatus() const {
    SyncStatus status;
    if (!control().backend_ || !shared_.sync.syncAdopted_.load(std::memory_order_acquire))
        return status;
    std::array<std::uint64_t, kSyncWords> words{};
    for (;;) {
        const auto seq = shared_.sync.syncSeq_.load(std::memory_order_acquire);
        if (seq & 1) {
            std::this_thread::yield();
            continue;
        }
        for (std::size_t i = 0; i < words.size(); ++i)
            words[i] = shared_.sync.syncWords_[i].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq == shared_.sync.syncSeq_.load(std::memory_order_relaxed)) break;
    }
    if (shared_.sync.syncSeq_.load(std::memory_order_acquire) == 0) return status;
    std::memcpy(static_cast<void*>(&status), words.data(), sizeof status);
    return status;
}

Status Engine::Impl::startSync() {
    // Always a runtime, "off" included: the callback adopts in publication
    // order, so service() frees those before the adopted one.
    auto rt = detail::SyncRuntime::create(control().syncConfig_, start_.config_.sampleRate,
                                          ++control().syncRuntimeIds_);
    if (!rt) return std::move(rt).error();
    shared_.sync.syncNext_.store(rt->get(), std::memory_order_release);
    control().syncRuntimes_.push_back(std::move(*rt));
    return {};
}

Status Engine::Impl::setSync(const SyncConfig& config) {
    if (config == control().syncConfig_) return {};
    // The plan changes when listening starts or stops, or the rate path does.
    const bool planChanged = config.listens() != control().syncConfig_.listens() ||
                             config.chases() != control().syncConfig_.chases();
    const bool sameRuntime = config.sameRuntime(control().syncConfig_);
    control().syncConfig_ = config;
    if (!config.chases()) control().syncScale_ = 1.0;
    if (!control().backend_) return {};
    if (sameRuntime && !control().syncRuntimes_.empty() &&
        control().syncRuntimes_.back().get() ==
            shared_.sync.syncNext_.load(std::memory_order_acquire))
        control().syncRuntimes_.back()->adjust(config);  // the receivers keep what they know
    else
        SUPPLE_TRY(startSync());
    if (planChanged && control().latest_) {
        const auto dir = control().plans_.empty() ? std::filesystem::path{}
                                                  : control().plans_.back()->projectDir;
        const auto session = control().latest_;
        SUPPLE_TRY(load(*session, dir));
    }
    return {};
}

void Engine::Impl::reclaimSync() {
    const auto* adopted = shared_.sync.syncAdopted_.load(std::memory_order_acquire);
    auto& runtimes = control().syncRuntimes_;
    const auto at = std::find_if(runtimes.begin(), runtimes.end(),
                                 [&](const auto& rt) { return rt.get() == adopted; });
    if (at != runtimes.end()) runtimes.erase(runtimes.begin(), at);
}

}  // namespace supple::engine
