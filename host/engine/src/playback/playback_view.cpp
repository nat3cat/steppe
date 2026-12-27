// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/playback_view.h"

#include <utility>

#include "playback/engine_impl.h"
#include "playback/plan.h"

namespace supple::engine::detail {

const Plan* PlaybackView::plan() const {
    return engine_.shared_.handoff.latestPlan_.load(std::memory_order_acquire);
}

const Plan* PlaybackView::planOf(std::uint64_t generation) const {
    for (const auto& plan : engine_.control().plans_)
        if (plan->generation == generation) return plan.get();
    return nullptr;
}

std::uint64_t PlaybackView::oldestPlan() const {
    const auto& plans = engine_.control().plans_;
    return plans.empty() ? 0 : plans.front()->generation;
}

std::uint64_t PlaybackView::planGeneration() const { return engine_.control().publishedGen_; }

const model::Session* PlaybackView::session() const { return engine_.control().latest_.get(); }
std::shared_ptr<const model::Session> PlaybackView::sharedSession() const {
    return engine_.control().latest_;
}

bool PlaybackView::anticipative() const { return engine_.start_.options_.anticipative; }
double PlaybackView::sampleRate() const { return engine_.start_.config_.sampleRate; }
std::int64_t PlaybackView::blockSize() const { return engine_.start_.config_.blockSize; }
std::int64_t PlaybackView::renderBlock() const { return engine_.start_.options_.renderBlock; }

std::uint64_t PlaybackView::epoch() const {
    return engine_.shared_.xport.epoch_.load(std::memory_order_acquire);
}

bool PlaybackView::playRequested() const { return engine_.playRequested(); }

TransportState PlaybackView::transport() const { return engine_.transport(); }

PlaybackView::Epoch PlaybackView::epochAndLoop() const {
    const auto t = engine_.transportSnapshot();
    return {t.epoch, t.loop};
}

std::optional<PlaybackView::Heard> PlaybackView::heard(std::uint64_t epoch) const {
    const auto& played = engine_.shared_.played;
    // Read until they belong together.
    for (int tries = 0; tries < 64; ++tries) {
        const auto e1 = played.rtPosEpoch_.load(std::memory_order_acquire);
        const auto s1 = played.rtStream_.load();
        const auto pos = played.rtPos_.load();
        const auto s2 = played.rtStream_.load();
        const auto e2 = played.rtPosEpoch_.load(std::memory_order_acquire);
        if (e1 != e2 || s1 != s2) continue;
        if (e1 != epoch) return std::nullopt;
        return Heard{s1, pos};
    }
    return std::nullopt;
}

std::int64_t PlaybackView::playedStream(std::uint64_t epoch) const {
    return engine_.playedStream(epoch);
}

std::optional<std::int64_t> PlaybackView::epochStart(std::uint64_t epoch) const {
    return engine_.epochStart(epoch);
}

std::int64_t PlaybackView::renderedStream(std::uint64_t epoch) const {
    // The renderer stores the stream before the epoch it relocated for.
    const auto& rendered = engine_.shared_.rendered;
    if (rendered.epochDone_.load(std::memory_order_acquire) != epoch) return 0;
    return rendered.renderedStream_.load();
}

PlayedRateClock PlaybackView::rateClock() const { return engine_.readRateClock(); }

std::optional<PlaybackView::HeardSong> PlaybackView::heardSong(std::uint64_t epoch) const {
    const auto published = rateClock();
    if (published.epoch != epoch || published.generation == 0) return std::nullopt;
    HeardSong out;
    out.song = published.clock.timeline;
    out.stream = published.stream;
    out.looping = published.looping != 0;
    out.loopStart = static_cast<std::int64_t>(published.loopStart);
    out.loopEnd = static_cast<std::int64_t>(published.loopEnd);
    return out;
}

std::uint64_t PlaybackView::misses() const { return engine_.anticipationMisses(); }

std::uint64_t PlaybackView::bridgeLate() const { return engine_.bridgeLateCycles(); }

std::optional<std::uint64_t> PlaybackView::xruns() const {
    const Backend* device = engine_.control().backend_;
    if (!device) return std::nullopt;
    return device->status().xruns;
}

std::uint64_t PlaybackView::processErrors() const { return engine_.processErrors(); }

bool PlaybackView::pluginFailed() const {
    // A lost bridge or a pool refusal can leave an effect playing dry without
    // a process error.
    const model::Session* session = this->session();
    if (!session) return false;
    for (const auto& [id, error] : engine_.plugins_.failedErrors())
        if (session->fx.find(id)) return true;
    return false;
}

void PlaybackView::warn(std::string message) const {
    engine_.control().warnings_.push_back(std::move(message));
}

void PlaybackView::wakeRenderer() const { engine_.wakeRenderer(); }

}  // namespace supple::engine::detail
