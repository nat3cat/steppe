// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine's metronome and count-in clicks (supple/engine/realtime.h).
#include "supple/engine/realtime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

#include "plan.h"

namespace supple::engine {

// --- metronome --------------------------------------------------------------------------------

void Engine::setMetronome(bool on, double gainDb) {
    shared_.count.metroGain_.store(static_cast<float>(std::pow(10.0, gainDb / 20.0)),
                                   std::memory_order_relaxed);
    shared_.count.metroOn_.store(on, std::memory_order_release);
}

void Engine::playCountIn(std::int64_t frames, std::int64_t beatFrames, int beatsPerBar) {
    if (!seekToPlayStart()) return;  // as play(), with its re-place (review round 81 E3)
    shared_.count.countFrames_.store(std::max<std::int64_t>(0, frames), std::memory_order_relaxed);
    shared_.count.countBeat_.store(std::max<std::int64_t>(1, beatFrames),
                                   std::memory_order_relaxed);
    shared_.count.countBar_.store(std::max(1, beatsPerBar), std::memory_order_relaxed);
    shared_.count.countSeq_.fetch_add(1, std::memory_order_release);
    placeCapture();  // a capture armed while stopped begins at the play position
    shared_.xport.wantPlaying_.store(true, std::memory_order_release);
    wakeRenderer();
    notifyMain();
}

void Engine::startClick(bool accent, double rate) SUPPLE_RT {  // a 40 ms decaying sine
    callback_.clickAge_ = 0;
    callback_.clickLength_ = static_cast<std::int64_t>(0.04 * rate);
    callback_.clickPhase_ = 0;
    callback_.clickStep_ = 2.0 * std::numbers::pi * (accent ? 1600.0 : 1100.0) / rate;
    callback_.clickAmp_ = accent ? 1.0f : 0.6f;
    callback_.clickEnv_ = 1.0f;
    callback_.clickDecay_ = static_cast<float>(std::exp(-1.0 / (0.008 * rate)));
}

float Engine::clickSample() SUPPLE_RT {
    if (callback_.clickAge_ < 0) return 0.0f;
    const float v = callback_.clickAmp_ * callback_.clickEnv_ *
                    static_cast<float>(std::sin(callback_.clickPhase_));
    callback_.clickPhase_ += callback_.clickStep_;
    callback_.clickEnv_ *= callback_.clickDecay_;
    if (++callback_.clickAge_ >= callback_.clickLength_) callback_.clickAge_ = -1;
    return v;
}

void Engine::countClicks(float* const* out, std::uint32_t k) SUPPLE_RT {
    const float gain = shared_.count.metroGain_.load(std::memory_order_relaxed);
    for (std::uint32_t i = 0; i < k; ++i, ++callback_.countPos_) {
        if (callback_.countPos_ % callback_.countBeatA_ == 0)
            startClick((callback_.countPos_ / callback_.countBeatA_) % callback_.countBarA_ == 0,
                       start_.deviceRate_.load(std::memory_order_relaxed));
        const float v = gain * clickSample();
        out[0][i] += v;
        out[1][i] += v;
    }
}

void Engine::addClicks(const detail::Plan& p, float* const* out, std::uint32_t offset,
                       std::int64_t pos, std::uint32_t k) SUPPLE_RT {
    const bool on = shared_.count.metroOn_.load(std::memory_order_acquire);
    if ((!on && callback_.clickAge_ < 0) || k == 0 || !p.timeMap) return;
    const time::TimeMap& tm = *p.timeMap;
    if (p.rateEnabled) {
        const auto& clock = *p.timelines[start_.options_.anticipative ? 1 : 0];
        const float gain = shared_.count.metroGain_.load(std::memory_order_relaxed);
        for (std::uint32_t i = 0; i < k; ++i) {
            const auto device = pos + i - p.outputLatency;
            const double here = clock.position(device);
            double before = clock.position(device - 1);
            // Wrapped: the window starts at the loop start and includes it, so
            // a beat there clicks after every wrap (a bound just below it fell
            // within the tolerance below and skipped that click).
            const bool wrapped =
                clock.cycle(clock.phase(device)) != clock.cycle(clock.phase(device - 1));
            if (wrapped) before = clock.loopStart();
            const double beat = tm.beatAt(p.startSeconds + here / p.rate);
            const double previousBeat = tm.beatAt(p.startSeconds + before / p.rate);
            const auto bb = tm.barBeat(beat);
            const auto meter = tm.meterAt(bb.bar);
            const double unit = 4. / meter.denominator;
            const double bar = tm.beatOfBar(bb.bar);
            const double index = std::floor((beat - bar) / unit + 1e-9);
            const double tick = bar + index * unit;
            const bool sinceBefore =
                wrapped ? tick >= previousBeat - 1e-9 : tick > previousBeat + 1e-9;
            if (on && sinceBefore && tick <= beat + 1e-9) startClick(index == 0, p.rate);
            const float value = gain * clickSample();
            out[0][offset + i] += value;
            out[1][offset + i] += value;
        }
        return;
    }
    const double s0 = p.startSeconds + static_cast<double>(pos) / p.rate;
    const double s1 = p.startSeconds + static_cast<double>(pos + k) / p.rate;
    const double b0 = tm.beatAt(s0), b1 = tm.beatAt(s1);
    // The meter's beats in [b0, b1): frame offsets, accented on a bar's first.
    std::array<std::uint32_t, 16> starts{};
    std::array<bool, 16> accents{};
    std::size_t n = 0;
    for (double cursor = b0; on && n < starts.size();) {
        const time::BarBeat bb = tm.barBeat(cursor);
        const time::MeterChange m = tm.meterAt(bb.bar);
        const double barStart = tm.beatOfBar(bb.bar);
        const double unit = 4.0 / static_cast<double>(m.denominator);
        const double index = std::ceil((cursor - barStart) / unit - 1e-9);
        const bool nextBar = index >= m.numerator;
        const double beat = nextBar ? tm.beatOfBar(bb.bar + 1) : barStart + index * unit;
        if (beat >= b1) break;
        const double at = (tm.secondsAt(beat) - s0) * p.rate;
        starts[n] = static_cast<std::uint32_t>(
            std::clamp(std::llround(at), 0LL, static_cast<long long>(k) - 1));
        accents[n] = nextBar || index == 0;
        ++n;
        cursor = beat + 1e-7;  // past this beat: the next ceil finds the next one
    }
    const float gain = shared_.count.metroGain_.load(std::memory_order_relaxed);
    std::size_t next = 0;
    for (std::uint32_t i = 0; i < k; ++i) {
        for (; next < n && starts[next] == i; ++next) startClick(accents[next], p.rate);
        if (callback_.clickAge_ < 0) continue;
        const float v = gain * clickSample();
        out[0][offset + i] += v;
        out[1][offset + i] += v;
    }
}

}  // namespace supple::engine
